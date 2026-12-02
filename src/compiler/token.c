#include "compiler/token.h"
#include "shic/io/print.h"
#include "shic/debug/assert.h"
#include <string.h>

const StringView TOKEN_KIND_SVS[] = {
#define X(ename, name) [CONCAT(TOKEN_, ename)] = STRINGVIEW(name),
	_TOKEN_LIST(X)
	_TOKEN_SEPARATOR_LIST(X)
	_TOKEN_KEYWORD_LIST(X)
#undef X
};

void token_kindDump(const Token *tok) {
	print("{}", token_kindSV(tok->kind));

	switch (tok->kind) {
		case (TOKEN_IDENT):
			print(":{}", tok->ident);
			break ;

		case (TOKEN_VALUE):
			print(":{}:{}", 
				tok->value, any_kindSV(tok->value));
			break ;

		default:
			break ;
	}
}

void token_infoDump(const Token *tok) {
	if (tok->kind == TOKEN_NEWLINE || tok->kind == TOKEN_EOF)
		return ;
	print("{} | {}\n{} | {t' '{}}^{t'~'{}}\n",
		tok->info.line, tok->info.lineSV,
		tok->info.line, tok->info.offset, 
		tok->info.length ? tok->info.length - 1 : 0);
}

TokenKind token_keywordGet(const StringView sv) {
	for (u64 i = _TOKEN_KEYWORD_START + 1; i < _TOKEN_KEYWORD_END; i++) {
		if (stringview_eq(TOKEN_KIND_SVS[i], sv))
			return i;
	}

	return TOKEN_EOF;
}

TokenKind token_seperatorGet(const char *cstr, const char **endptr) {
	for (u64 i = _TOKEN_SEPARATOR_START + 1; i < _TOKEN_SEPARATOR_END; i++) {
		const StringView current = TOKEN_KIND_SVS[i];

		if (current.len >= 1) {
			if (strncmp(cstr, current.str, current.len))
				continue ;
		}
		else if (!current.str || *current.str != *cstr)
			continue ;

		if (endptr)
			*endptr = cstr + current.len;
		return i;
	}

	return TOKEN_EOF;
}

StringView token_kindSV(TokenKind kind) {
	return TOKEN_KIND_SVS[kind];
}
