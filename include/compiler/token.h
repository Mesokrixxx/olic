#pragma once

#include "shic/types/any.h"

#define _TOKEN_KEYWORD_LIST(X) \
	X(LET, "let") \
	X(FN, "fn") \
	X(RETURN, "return") \
	X(FALSE, "false") \
	X(TRUE, "true") \
	X(I32, "i32")

#define _TOKEN_SEPARATOR_LIST(X) \
	X(ASSIGN, "=") \
	X(ADD, "+") \
	X(SUB, "-") \
	X(STAR, "*") \
	X(DIV, "/") \
	X(COLON, ":") \
	X(LPAREN, "(") \
	X(RPAREN, ")") \
	X(LCBRACKET, "{") \
	X(RCBRACKET, "}") \
	X(COMMA, ",")

typedef enum : u8 {
	TOKEN_EOF,
	TOKEN_NEWLINE,
	TOKEN_IDENT,
	TOKEN_VALUE,
#define X(name, _) CONCAT(TOKEN_, name),
	_TOKEN_KEYWORD_START,
	_TOKEN_KEYWORD_LIST(X)
	_TOKEN_SEPARATOR_START,
	_TOKEN_SEPARATOR_LIST(X)
#undef X
} TokenKind;

typedef struct {
	StringView lineSV;
	u64 line, offset, length;
} TokenInfo;

typedef struct {
	TokenKind kind;
	union {
		StringView ident;
		Any value;
	};
	TokenInfo info;
} Token;

void token_kindDump(const Token *tok);
void token_infoDump(const Token *tok);
TokenKind token_keywordGet(const StringView sv);
TokenKind token_seperatorGet(const char *cstr, const char **endptr);
