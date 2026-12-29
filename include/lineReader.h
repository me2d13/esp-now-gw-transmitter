#pragma once

// Collects bytes from the serial link into lines. No Arduino dependencies, so it can be unit tested.

#include <stddef.h>

template <size_t SIZE>
class LineReader {
public:
    enum class Result { Pending, Line, TooLong };

    // Feed one byte. After Line, text() holds the complete line until the next call.
    // A line that does not fit is skipped up to its end and reported once as TooLong.
    Result feed(char c) {
        if (m_complete) {
            m_length = 0;
            m_complete = false;
        }
        if (c == '\n') {
            const bool overflow = m_overflow;
            m_overflow = false;
            m_complete = true;
            m_buffer[overflow ? 0 : m_length] = '\0';
            return overflow ? Result::TooLong : Result::Line;
        }
        if (c == '\r' || m_overflow) return Result::Pending;
        if (m_length >= SIZE - 1) {
            m_overflow = true;
            return Result::Pending;
        }
        m_buffer[m_length++] = c;
        return Result::Pending;
    }

    const char *text() const { return m_buffer; }

private:
    char m_buffer[SIZE] = {0};
    size_t m_length = 0;
    bool m_complete = false;
    bool m_overflow = false;
};
