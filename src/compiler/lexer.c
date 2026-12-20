#include "compiler/lexer.h"
#include "shic/io/print.h"
#include "shic/debug/log.h"
#include "shic/error/error.h"
#include <ctype.h>

static StringView getLine(const char *str) {
	return stringview_rchop(stringview_getLine(str), 1);
}

static bool escapeDecode(char c, char *out) {
	switch (c) {
		case ('\\'): *out = '\\'; return true;
		case ('a'): *out = '\a'; return true;
		case ('b'): *out = '\b'; return true;
		case ('t'): *out = '\t'; return true;
		case ('n'): *out = '\n'; return true;
		case ('v'): *out = '\v'; return true;
		case ('f'): *out = '\f'; return true;
		case ('r'): *out = '\r'; return true;
		case ('0'): *out = '\0'; return true;
		case ('\''): *out = '\''; return true;
		case ('"'): *out = '"'; return true;
		default:
			return false;
	}
}

static bool isCForIdent(char c) {
	return isalnum(c) || c == '_';
}

Lexer *lexer_create(Allocator *allocator) {
	Dynlist(Token) tokens;
	dynlist_init(allocator, &tokens, 32);

	Dynlist(String) strings;
	dynlist_init(allocator, &strings);

	Lexer *lexer = allocator_alloc(allocator, sizeof(Lexer));
	*lexer = (Lexer){
		.allocator = allocator,
		.tokens = tokens,
		.strings = strings,
	};

	return lexer;
}

bool lexer_tokenize(Lexer *lexer, const File *file, const char *filePath) {
	dynlist_clear(lexer->tokens);

	const char *content = file->content;
	const u64 contentSize = string_length(file->content);

	TokenInfo info = {
		.lineSV = getLine(content),
		.line = 1,
	};

	u64 i = 0;
	while (i < contentSize) {
		char c = content[i];

		info.offset = content + i - info.lineSV.str;
		info.length = 0;
		Token tok = { .info = info };

		if (c == '\n') {
			tok.kind = TOKEN_NEWLINE;
			i++;
			info.line++;
			info.lineSV = getLine(content + i);
		}

		else if (isspace(c)) {
			i++;
			continue ;
		}

		else if (isalpha(c) || (c == '_' && isCForIdent(content[i + 1]))) {
			StringView sv = { .str = content + i };

			i++;
			while (isCForIdent(content[i]))
				i++;
			sv.len = content + i - sv.str;
			tok.kind = token_keywordGet(sv);
			switch (tok.kind) {
				case (TOKEN_EOF):
					tok.kind = TOKEN_IDENT;
					tok.ident = sv;
					break ;

				case (TOKEN_FALSE):
				case (TOKEN_TRUE):
					tok.value = any((bool)(tok.kind == TOKEN_TRUE));
					tok.kind = TOKEN_VALUE;
					break ;

				default: break ;
			}
			tok.info.length = sv.len;
		}

		else if ((c == '.' && isdigit(content[i + 1])) || isdigit(c)) {
			const char *start = content + i;
			const char *end = nullptr;

			Any value = any_parseNumber(start, &end);
			
			tok.kind = TOKEN_VALUE;
			tok.info.length = end - start;
			if (value.kind == ANY_UNKNOWN) {
				error("[{}] {}", filePath, error_get());
				token_infoDump(&tok);
				return false;
			}
			tok.value = value;
			i += tok.info.length;
		}

		else if (c == '\'') {
			const char *start = content + i;

			tok.kind = TOKEN_VALUE;
			i++;

			u8 value;
			if (content[i] == '\'' || !content[i]) {
				error("[{}] {}", 
					filePath,
					content[i] ? "empty character constant" : "unclosed character constant");
				token_infoDump(&tok);
				return false;
			}

			else if (content[i] == '\\') {
				char escapedChar;

				i++;
				if (!escapeDecode(content[i++], &escapedChar)) {
					error("[{}] invalid escape character constant", filePath);
					token_infoDump(&tok);
					return false;
				}
				value = escapedChar;
			}

			else
				value = content[i++];

			if (content[i++] != '\'') {
				error("[{}] invalid character constant", filePath);
				token_infoDump(&tok);
				return false;
			}

			tok.value = any((char)value);
			tok.info.length = (content + i) - start;
		}

		else if (c == '"') {
			const char *start = content + i;
			tok.kind = TOKEN_VALUE;
			i++;
			
			String decoded;
			string_init(lexer->allocator, &decoded, nullptr, 16);

			while (true) {
				char c = content[i];
				if (!c || c == '\n') {
					tok.info.length = (content + i) - tok.info.lineSV.str;
					error("[{}] unclosed string", filePath);
					token_infoDump(&tok);
					return false;
				}
				if (c == '"')
					break ;

				i++;
				if (c == '\\') {
					char escapedChar;
					
					if (!escapeDecode(content[i++], &escapedChar)) {
						error("[{}] invalid escape character constant", filePath);
						token_infoDump(&tok);
						return false;
					}
					c = escapedChar;
				}
				string_append(&decoded, c);
			}
			i++;
			tok.info.length = (content + i) - start;
			
			StringView sv = {
				.str = decoded,
				.len = string_length(decoded),
			};
			dynlist_pushBack(&lexer->strings, &decoded);
			tok.value = any(sv);
		}

		else {
			const char *start = content + i;
			const char *end = nullptr;

			tok.kind = token_seperatorGet(start, &end);
			if (tok.kind == TOKEN_EOF) {
				tok.kind = _TOKEN_SEPARATOR_START;
				error("[{}] unexpected character", filePath);
				token_infoDump(&tok);
				return false;
			}

			if (tok.kind == TOKEN_COMMENT) {
				i += info.lineSV.len - ((content + i) - info.lineSV.str);
				continue ;
			}

			tok.info.length = end - start;
			i += tok.info.length;
		}

		dynlist_pushBack(&lexer->tokens, &tok);
	}
	info.offset = info.lineSV.len;
	dynlist_pushBack(&lexer->tokens, (&(Token){ .kind = TOKEN_EOF, .info = info }));
	return true;
}

void lexer_dump(const Lexer *lexer) {
	dynlist_forEach(lexer->tokens, it) {
		const Token *current = it.elem;

		token_kindDump(current);
		print(" ");
		if (current->kind == TOKEN_NEWLINE)
			print("\n");
	}
	print("\n");
} 

void lexer_destroy(Lexer *lexer) {
	if (!lexer)
		return ;
	dynlist_forEach(lexer->strings, it)
		string_destroy(*it.elem);
	dynlist_destroy(lexer->strings);
	dynlist_destroy(lexer->tokens);
	allocator_free(lexer->allocator, lexer);
}
