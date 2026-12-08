#pragma once

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "ast.h"

namespace tq {

struct SqlError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

enum class Tok { End, Ident, Keyword, Number, String, Blob, Op };

struct Token {
    Tok type = Tok::End;
    std::string text;  // keywords are upper-cased; identifiers keep their case
    std::size_t pos = 0;
    std::size_t len = 0;
};

std::vector<Token> tokenize(std::string_view sql);
bool isKeyword(std::string_view upper);

// Splits a script into statements (respecting quotes and comments).
std::vector<std::string> splitStatements(std::string_view script);

Statement parseStatement(std::string_view sql);
SelectPtr parseSelect(std::string_view sql);
ExprPtr parseExpression(std::string_view sql);

}  // namespace tq
