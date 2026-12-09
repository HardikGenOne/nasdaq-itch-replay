#include "feed.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

namespace {

using namespace itch;
using Clock = std::chrono::steady_clock;
constexpr std::size_t default_capacity = 131072;

std::size_t positive_number(std::string_view input) {
    std::size_t number{};
    const auto end = input.data() + input.size();
    const auto result = std::from_chars(input.data(), end, number);
    if (result.ec != std::errc{} || result.ptr != end || number == 0) {
        throw std::invalid_argument("expected a positive integer");
    }
    return number;
}

void print_quote(const std::optional<Quote>& quote) {
    if (quote) {
        std::cout << ',' << quote->price << ',' << quote->level.quantity;
    } else {
        std::cout << ",,";
    }
}

void verify_event(ReferenceBook& reference, FlatBook& flat, const Event& event) {
    const auto old = reference.order(event.id);
    reference.apply(event);
    flat.apply(event);
    const OrderId new_id = event.action == Action::replace ? event.replacement : event.id;
    const auto updated = reference.order(new_id);
    if (reference.bbo() != flat.bbo() || reference.size() != flat.size()
        || reference.order(event.id) != flat.order(event.id) || updated != flat.order(new_id)
        || (old && reference.level(old->side, old->price) != flat.level(old->side, old->price))
        || (updated && reference.level(updated->side, updated->price) != flat.level(updated->side, updated->price))) {
        throw std::runtime_error("book implementations diverged");
    }
}

void replay(std::istream& input, std::string_view symbol, std::size_t capacity,
            std::size_t frame_limit, bool verify) {
    FeedReader reader(input);
    Decoder decoder(symbol);
    FlatBook flat(capacity);
    std::optional<ReferenceBook> reference;
    if (verify) {
        reference.emplace(capacity);
    } else {
        std::cout << "timestamp_ns,bid_price_1e4,bid_shares,ask_price_1e4,ask_shares\n";
    }

    std::size_t frames = 0;
    std::size_t updates = 0;
    std::size_t peak_orders = 0;
    bool end_of_messages = false;
    Bbo previous;
    while (frames != frame_limit) {
        try {
            const Message message = reader.next();
            if (message.empty()) {
                break;
            }
            const auto event = decoder.decode(message);
            ++frames;
            if (message.front() == 'S' && message[11] == 'C') {
                end_of_messages = true;
            }
            if (!event) {
                continue;
            }
            ++updates;
            if (reference) {
                verify_event(*reference, flat, *event);
            } else {
                flat.apply(*event);
                const auto quote = flat.bbo();
                if (quote != previous) {
                    std::cout << event->timestamp;
                    print_quote(quote.bid);
                    print_quote(quote.ask);
                    std::cout << '\n';
                    previous = quote;
                }
            }
            peak_orders = std::max(peak_orders, flat.size());
        } catch (const std::exception& error) {
            throw std::runtime_error("after " + std::to_string(frames) + " decoded frames: " + error.what());
        }
    }

    if (!decoder.found_symbol()) {
        throw std::runtime_error("symbol not found in the ITCH stock directory");
    }
    if (updates == 0) {
        throw std::runtime_error("no order updates for the selected symbol");
    }
    std::cerr << (verify ? "verified" : "replayed") << " frames=" << frames << " updates=" << updates
              << " peak_active_orders=" << peak_orders << " final_active_orders=" << flat.size()
              << " stop=" << (frames == frame_limit ? "frame_limit" : "eof")
              << " end_of_messages=" << (end_of_messages ? "yes" : "no") << '\n';
}

struct Frame {
    std::size_t offset;
    std::size_t size;
};

struct Workload {
    std::vector<Byte> bytes;
    std::vector<Frame> frames;
    std::vector<Event> events;
};

Workload load_workload(std::istream& input, std::string_view symbol, std::size_t capacity) {
    FeedReader reader(input);
    Decoder decoder(symbol);
    ReferenceBook reference(capacity);
    FlatBook flat(capacity);
    Workload result;
    for (auto message = reader.next(); !message.empty(); message = reader.next()) {
        result.frames.push_back({result.bytes.size(), message.size()});
        result.bytes.insert(result.bytes.end(), message.begin(), message.end());
        const auto event = decoder.decode(message);
        if (event) {
            verify_event(reference, flat, *event);
            result.events.push_back(*event);
        }
    }
    if (result.events.empty()) {
        throw std::runtime_error("benchmark workload has no updates for the selected symbol");
    }
    return result;
}

std::uint64_t checksum_step(std::uint64_t checksum, Bbo bbo) {
    const auto bid = bbo.bid ? bbo.bid->level.quantity + bbo.bid->price : 0;
    const auto ask = bbo.ask ? bbo.ask->level.quantity + bbo.ask->price : 0;
    return (checksum * 31) ^ (bid + ask * 3);
}

template <typename Book, typename Operations>
void measure(std::string_view implementation, std::string_view stage, std::size_t capacity,
             std::size_t count, Operations operations) {
    Book warmup(capacity);
    operations(warmup, [](auto&& operation) { return operation(); });

    Book throughput_book(capacity);
    const auto start = Clock::now();
    const auto throughput_checksum = operations(throughput_book, [](auto&& operation) { return operation(); });
    const double seconds = std::chrono::duration<double>(Clock::now() - start).count();

    Book latency_book(capacity);
    std::vector<double> samples(count);
    std::size_t index = 0;
    const auto latency_checksum = operations(latency_book, [&](auto&& operation) {
        const auto before = Clock::now();
        const auto result = operation();
        const auto after = Clock::now();
        samples[index++] = std::chrono::duration<double, std::nano>(after - before).count();
        return result;
    });
    if (throughput_checksum != latency_checksum || index != count) {
        throw std::runtime_error("benchmark passes diverged");
    }
    std::sort(samples.begin(), samples.end());
    const auto quantile = [&](std::size_t numerator) {
        // Nearest-rank percentile with an integer denominator of 1000.
        return samples[(samples.size() * numerator + 999) / 1000 - 1];
    };

    std::cout << implementation << ',' << stage << ',' << count << ','
              << std::fixed << std::setprecision(1) << static_cast<double>(count) / seconds << ','
              << quantile(500) << ',' << quantile(990) << ',' << quantile(999) << ','
              << throughput_checksum << '\n';
}

void benchmark(std::istream& input, std::string_view symbol, std::size_t capacity) {
    const auto workload = load_workload(input, symbol, capacity);
    const auto book = [&](auto& order_book, auto run) {
        std::uint64_t checksum = 0;
        for (const auto& event : workload.events) {
            const auto quote = run([&] {
                order_book.apply(event);
                return order_book.bbo();
            });
            checksum = checksum_step(checksum, quote);
        }
        return checksum;
    };
    const auto decoded = [&](auto& order_book, auto run) {
        Decoder decoder(symbol);
        std::uint64_t checksum = 0;
        for (const auto& frame : workload.frames) {
            const auto quote = run([&]() -> std::optional<Bbo> {
                const auto event = decoder.decode({workload.bytes.data() + frame.offset, frame.size});
                if (!event) {
                    return {};
                }
                order_book.apply(*event);
                return order_book.bbo();
            });
            if (quote) {
                checksum = checksum_step(checksum, *quote);
            }
        }
        return checksum;
    };

    std::cout << "implementation,stage,operations,ops_per_second,p50_ns,p99_ns,p999_ns,checksum\n";
    measure<ReferenceBook>("reference", "book_update", capacity, workload.events.size(), book);
    measure<FlatBook>("flat", "book_update", capacity, workload.events.size(), book);
    measure<ReferenceBook>("reference", "decode_to_quote", capacity, workload.frames.size(), decoded);
    measure<FlatBook>("flat", "decode_to_quote", capacity, workload.frames.size(), decoded);
}

} // namespace

int main(int argc, char** argv) {
    try {
        std::ios::sync_with_stdio(false);
        std::cin.tie(nullptr);
        if (argc < 4 || argc > 6) {
            std::cerr << "usage: itch-replay replay|verify FILE|- SYMBOL [CAPACITY] [FRAME_LIMIT]\n"
                      << "       itch-replay bench FILE|- SYMBOL [CAPACITY]\n";
            return 2;
        }
        const std::string_view command(argv[1]);
        const auto capacity = argc >= 5 ? positive_number(argv[4]) : default_capacity;
        const auto limit = argc == 6 ? positive_number(argv[5]) : std::numeric_limits<std::size_t>::max();
        const std::string_view path(argv[2]);
        std::ifstream file;
        if (path != "-") {
            file.open(argv[2], std::ios::binary);
            if (!file) {
                throw std::runtime_error("cannot open input");
            }
        }
        auto& input = path == "-" ? std::cin : file;
        if (command == "replay" || command == "verify") {
            replay(input, argv[3], capacity, limit, command == "verify");
        } else if (command == "bench" && argc <= 5) {
            benchmark(input, argv[3], capacity);
        } else {
            throw std::invalid_argument("invalid command or argument count");
        }
        if (!std::cout.flush()) {
            throw std::runtime_error("output write failed");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << '\n';
        return 1;
    }
}
