#include "compiler/token.h"
#include "shic/io/print.h"
#include "shic/debug/assert.h"
#include <string.h>

void token_kindDump(const Token *tok) {
	switch (tok->kind) {
		case (TOKEN_EOF):
			print("EOF");
			break ;

		case (TOKEN_NEWLINE):
			print("NL");
			break ;

		case (TOKEN_IDENT):
			print("ident:{}", tok->ident);
			break ;

		case (TOKEN_VALUE):
			print("value:{}:{}", 
				tok->value, any_kindSV(tok->value));
			break ;

#define X(ename, name) case (CONCAT(TOKEN_, ename)): print("{}", name); break ;
		_TOKEN_KEYWORD_LIST(X)
		_TOKEN_SEPARATOR_LIST(X)
#undef X

		default:
			unreachable();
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
	const StringView TOKEN_KEYWORD_SVS[] = {
#define X(_, name) STRINGVIEW(name),
		_TOKEN_KEYWORD_LIST(X)
#undef X
	};

	for (u64 i = 0; i < ARRAY_SIZE(TOKEN_KEYWORD_SVS); i++) {
		if (stringview_eq(TOKEN_KEYWORD_SVS[i], sv))
			return _TOKEN_KEYWORD_START + i + 1;
	}

	return TOKEN_EOF;
}

TokenKind token_seperatorGet(const char *cstr, const char **endptr) {
	const StringView TOKEN_SEPARATOR_SVS[] = {
#define X(_, name) STRINGVIEW(name),
		_TOKEN_SEPARATOR_LIST(X)
#undef X
	};

	for (u64 i = 0; i < ARRAY_SIZE(TOKEN_SEPARATOR_SVS); i++) {
		const StringView current = TOKEN_SEPARATOR_SVS[i];

		if (current.len >= 1) {
			if (strncmp(cstr, current.str, current.len))
				continue ;
		}
		else if (*current.str != *cstr)
			continue ;

		if (endptr)
			*endptr = cstr + current.len;
		return _TOKEN_SEPARATOR_START + i + 1;
	}

	return TOKEN_EOF;
}
