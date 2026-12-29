#include "ScriptReader.h"
#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <cstdio>
#include <spdlog/spdlog.h>

namespace MapEditor {
namespace IO {
namespace {

[[nodiscard]] constexpr bool isSpaceChar(int c) noexcept {
    return c != EOF && Utils::isAsciiSpace(static_cast<char>(c));
}

[[nodiscard]] constexpr bool isDigitChar(int c) noexcept {
    return c != EOF && Utils::isAsciiDigit(static_cast<char>(c));
}

[[nodiscard]] constexpr bool isAlphaChar(int c) noexcept {
    return c != EOF && Utils::isAsciiAlpha(static_cast<char>(c));
}

[[nodiscard]] constexpr bool isAlnumChar(int c) noexcept {
    return c != EOF && Utils::isAsciiAlnum(static_cast<char>(c));
}

} // namespace

ScriptReader::~ScriptReader() {
    if (file_.is_open()) {
        file_.close();
    }
}

bool ScriptReader::open(const std::filesystem::path& path) {
    if (file_.is_open()) {
        file_.close();
    }

    const std::string utf8_name = Utils::fromUtf8Path(path);
    file_.open(path, std::ios::binary);
    if (!file_.is_open()) {
        spdlog::error("ScriptReader: Cannot open file '{}'", utf8_name);
        return false;
    }

    filename_ = utf8_name;
    line_ = 1;
    token = TokenType::EndOfFile;
    return true;
}

bool ScriptReader::open(const std::string& filename) {
    return open(Utils::toUtf8Path(filename));
}

void ScriptReader::close() {
    if (file_.is_open()) {
        file_.close();
    }
}

int ScriptReader::peekChar() {
    return file_.peek();
}

int ScriptReader::getChar() {
    int c = file_.get();
    if (c == '\n') {
        line_++;
    }
    return c;
}

void ScriptReader::skipWhitespaceAndComments() {
    while (true) {
        int c = peekChar();
        
        // Skip whitespace
        if (isSpaceChar(c)) {
            getChar();
            continue;
        }
        
        // Skip // comments
        if (c == '/') {
            getChar();
            int next = peekChar();
            if (next == '/') {
                // Skip until end of line
                while ((c = getChar()) != EOF && c != '\n') {}
                continue;
            } else {
                // Not a comment, push back would be needed but we'll treat / as special
                special_value_ = '/';
                token = TokenType::Special;
                return;
            }
        }
        
        // Skip # comments (common in old scripts)
        if (c == '#') {
            while ((c = getChar()) != EOF && c != '\n') {}
            continue;
        }
        
        break;
    }
}

void ScriptReader::nextToken() {
    skipWhitespaceAndComments();
    
    // Check if we already set a special token during comment skip
    if (token == TokenType::Special && special_value_ == '/') {
        return;
    }
    
    int c = peekChar();
    
    if (c == EOF) {
        token = TokenType::EndOfFile;
        return;
    }
    
    // String literal
    if (c == '"') {
        getChar(); // consume opening quote
        string_value_.clear();
        
        while ((c = getChar()) != EOF && c != '"') {
            if (c == '\\') {
                int escaped = getChar();
                switch (escaped) {
                    case 'n': string_value_ += '\n'; break;
                    case 't': string_value_ += '\t'; break;
                    case '\\': string_value_ += '\\'; break;
                    case '"': string_value_ += '"'; break;
                    default: string_value_ += static_cast<char>(escaped); break;
                }
            } else {
                string_value_ += static_cast<char>(c);
            }
        }
        
        token = TokenType::String;
        return;
    }
    
    // Number or Byte sequence (like 0-4 for SEC coordinates)
    // Reference: tibia-game script.cc lines 449-500
    if (isDigitChar(c)) {
        bytes_.clear();
        int current_number = getChar() - '0';
        
        // Keep reading digits
        while (isDigitChar(peekChar())) {
            current_number = current_number * 10 + (getChar() - '0');
        }
        
        // Check if this is a byte sequence (digit followed by - followed by digit)
        if (peekChar() == '-') {
            getChar(); // consume the '-'
            
            // Check if there's another digit after the -
            if (!isDigitChar(peekChar())) {
                // Not a valid byte sequence - put the '-' back so it can be 
                // parsed as a separate Special token on the next call
                file_.unget();
                number_value_ = current_number;
                token = TokenType::Number;
                return;
            }
            
            // This is a byte sequence like "0-4" or "0-4-7"
            bytes_.push_back(static_cast<uint8_t>(current_number));
            
            while (true) {
                current_number = getChar() - '0';
                while (isDigitChar(peekChar())) {
                    current_number = current_number * 10 + (getChar() - '0');
                }
                bytes_.push_back(static_cast<uint8_t>(current_number));
                
                // Check for more bytes
                if (peekChar() != '-') {
                    break;
                }
                getChar(); // consume the '-'
                
                if (!isDigitChar(peekChar())) {
                    // Trailing '-' at end of byte sequence - put it back
                    file_.unget();
                    break;
                }
            }
            
            token = TokenType::Bytes;
            return;
        }
        
        // Just a regular number
        number_value_ = current_number;
        token = TokenType::Number;
        return;
    }
    
    // Identifier
    if (isAlphaChar(c) || c == '_') {
        string_value_.clear();
        while ((c = peekChar()) != EOF && (isAlnumChar(c) || c == '_')) {
            string_value_ += static_cast<char>(getChar());
        }
        
        // Convert to lowercase (ASCII)
        for (char& ch : string_value_) {
            ch = Utils::toLowerAsciiChar(ch);
        }
        
        token = TokenType::Identifier;
        return;
    }
    
    // Special characters
    special_value_ = static_cast<char>(getChar());
    token = TokenType::Special;
}

int ScriptReader::readNumber() {
    nextToken();
    
    // Handle negative sign as special
    int sign = 1;
    if (token == TokenType::Special && special_value_ == '-') {
        sign = -1;
        nextToken();
    }
    
    if (token != TokenType::Number) {
        error("Number expected");
        return 0;
    }
    return number_value_ * sign;
}

std::string ScriptReader::readString() {
    nextToken();
    if (token != TokenType::String) {
        error("String expected");
        return "";
    }
    return string_value_;
}

void ScriptReader::readSymbol(char expected) {
    nextToken();
    if (token != TokenType::Special || special_value_ != expected) {
        error(std::string("Expected '") + expected + "'");
    }
}

std::string ScriptReader::getIdentifier() const {
    return string_value_;
}

int ScriptReader::getNumber() const {
    return number_value_;
}

std::string ScriptReader::getString() const {
    return string_value_;
}

char ScriptReader::getSpecial() const {
    return special_value_;
}

const std::vector<uint8_t>& ScriptReader::getBytes() const {
    return bytes_;
}

void ScriptReader::error(const std::string& message) {
    spdlog::error("ScriptReader error in '{}' line {}: {}", filename_, line_, message);
}

} // namespace IO
} // namespace MapEditor
