#pragma once

#include "book.hpp"

#include <array>
#include <istream>
#include <span>
#include <string>
#include <string_view>

namespace itch {

using Byte = unsigned char;
using Message = std::span<const Byte>;

inline std::uint64_t big_endian(Message data, std::size_t offset, std::size_t length) {
    std::uint64_t value = 0;
    for (std::size_t i = offset; i < offset + length; ++i) {
        value = (value << 8) | data[i];
    }
    return value;
}

class FeedReader {
public:
    explicit FeedReader(std::istream& input) : input_(input) {}

    // The returned view remains valid until the next read.
    Message next() {
        std::array<Byte, 2> header{};
        input_.read(reinterpret_cast<char*>(header.data()), header.size());
        if (input_.gcount() == 0 && input_.eof() && !input_.bad()) {
            return {};
        }
        if (!input_) {
            throw std::runtime_error("truncated or unreadable ITCH frame header");
        }

        const auto size = big_endian(header, 0, header.size());
        if (size == 0) {
            throw std::runtime_error("zero-length ITCH frame");
        }
        input_.read(reinterpret_cast<char*>(buffer_.data()), static_cast<std::streamsize>(size));
        if (!input_) {
            throw std::runtime_error("truncated or unreadable ITCH frame payload");
        }
        return {buffer_.data(), static_cast<std::size_t>(size)};
    }

private:
    std::istream& input_;
    std::array<Byte, 65535> buffer_{};
};

class Decoder {
public:
    explicit Decoder(std::string_view symbol) : symbol_(symbol) {
        if (symbol.empty() || symbol.size() > 8 || symbol.back() == ' ') {
            throw std::invalid_argument("symbol must contain 1 to 8 characters with no trailing space");
        }
    }

    std::optional<Event> decode(Message message) {
        if (message.empty()) {
            throw std::runtime_error("empty ITCH message");
        }

        const auto type = message[0];
        switch (type) {
        case 'R': {
            require_size(message, 39);
            std::string_view stock(reinterpret_cast<const char*>(message.data() + 11), 8);
            while (!stock.empty() && stock.back() == ' ') {
                stock.remove_suffix(1);
            }
            if (stock == symbol_) {
                locate_ = big_endian(message, 1, 2);
            }
            return {};
        }
        case 'A': require_size(message, 36); break;
        case 'F': require_size(message, 40); break;
        case 'E': require_size(message, 31); break;
        case 'C': require_size(message, 36); break;
        case 'X': require_size(message, 23); break;
        case 'D': require_size(message, 19); break;
        case 'U': require_size(message, 35); break;
        case 'S': require_size(message, 12); return {};
        default: return {};
        }

        if (!locate_ || big_endian(message, 1, 2) != *locate_) {
            return {};
        }

        Event event;
        event.timestamp = big_endian(message, 5, 6);
        event.id = big_endian(message, 11, 8);
        switch (type) {
        case 'A':
        case 'F':
            if (message[19] != 'B' && message[19] != 'S') {
                throw std::runtime_error("invalid ITCH order side");
            }
            event.action = Action::add;
            event.side = message[19] == 'B' ? Side::buy : Side::sell;
            event.quantity = static_cast<Quantity>(big_endian(message, 20, 4));
            event.price = static_cast<Price>(big_endian(message, 32, 4));
            break;
        case 'E':
        case 'C':
        case 'X':
            event.action = Action::reduce;
            event.quantity = static_cast<Quantity>(big_endian(message, 19, 4));
            break;
        case 'D':
            event.action = Action::erase;
            break;
        case 'U':
            event.action = Action::replace;
            event.replacement = big_endian(message, 19, 8);
            event.quantity = static_cast<Quantity>(big_endian(message, 27, 4));
            event.price = static_cast<Price>(big_endian(message, 31, 4));
            break;
        }
        return event;
    }

    bool found_symbol() const { return locate_.has_value(); }

private:
    static void require_size(Message message, std::size_t expected) {
        if (message.size() != expected) {
            throw std::runtime_error("invalid length for supported ITCH message");
        }
    }

    std::string symbol_;
    std::optional<std::uint64_t> locate_;
};

} // namespace itch
