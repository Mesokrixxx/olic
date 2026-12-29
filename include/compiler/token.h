#pragma once

#include "shic/types/any.h"

#define _TOKEN_LIST(X) \
	X(EOF, "eof") \
	X(NEWLINE, "newline") \
	X(IDENT, "ident") \
	X(VALUE, "value")

#define _TOKEN_KEYWORD_LIST(X) \
	X(MATCH, "match") \
	X(ENUM, "enum") \
	X(UNION, "union") \
	X(MUT, "mut") \
	X(TYPENAME, "typename") \
	X(LOOP, "loop") \
	X(BREAK, "break") \
	X(CONTINUE, "continue") \
	X(LET, "let") \
	X(FN, "fn") \
	X(EXTERN, "extern") \
	X(IF, "if") \
	X(ELSE, "else") \
	X(RETURN, "return") \
	X(FALSE, "false") \
	X(TRUE, "true") \
	X(AS, "as")

#define _TOKEN_SEPARATOR_LIST(X) \
	X(VARIADIC, "..") \
	X(COMMENT, "//") \
	X(INC, "++") \
	X(DEC, "--") \
	X(AND, "&&") \
	X(OR, "||") \
	X(GE, ">=") \
	X(LE, "<=") \
	X(EQ, "==") \
	X(NE, "!=") \
	X(NOT, "!") \
	X(BAND, "&") \
	X(BOR, "|") \
	X(MODULO, "%") \
	X(GR, ">") \
	X(LR, "<") \
	X(ASSIGN, "=") \
	X(ADD, "+") \
	X(SUB, "-") \
	X(STAR, "*") \
	X(SLASH, "/") \
	X(COLON, ":") \
	X(LPAREN, "(") \
	X(RPAREN, ")") \
	X(LCBRACKET, "{") \
	X(RCBRACKET, "}") \
	X(LBRACKET, "[") \
	X(RBRACKET, "]") \
	X(COMMA, ",") \
	X(DOT, ".") \
	X(WILDCARD, "_")

typedef enum : u8 {
#define X(name, _) CONCAT(TOKEN_, name),
	_TOKEN_LIST(X)
	_TOKEN_KEYWORD_START,
	_TOKEN_KEYWORD_LIST(X)
	_TOKEN_KEYWORD_END,
	_TOKEN_SEPARATOR_START,
	_TOKEN_SEPARATOR_LIST(X)
	_TOKEN_SEPARATOR_END,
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
StringView token_kindSV(TokenKind kind);
