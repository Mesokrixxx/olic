#include "compiler/lexer.h"
#include "shic/io/print.h"
#include "shic/debug/log.h"
#include "shic/error/error.h"
#include <ctype.h>

static StringView getLine(const char *str) {
	return stringview_rchop(stringview_getLine(str), 1);
}

Lexer *lexer_create(Allocator *allocator) {
	Dynlist(Token) tokens;
	dynlist_init(allocator, &tokens, 32);

	Lexer *lexer = allocator_alloc(allocator, sizeof(Lexer));
	*lexer = (Lexer){
		.allocator = allocator,
		.tokens = tokens,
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

		else if (isalpha(c) || c == '_') {
			StringView sv = { .str = content + i };

			i++;
			while (isalnum(content[i]) || content[i] == '_')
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
				i++;
				switch (content[i++]) {
					case ('\\'): value = '\\'; break ;
					case ('a'): value = '\a'; break ;
					case ('b'): value = '\b'; break ;
					case ('t'): value = '\t'; break ;
					case ('n'): value = '\n'; break ;
					case ('v'): value = '\v'; break ;
					case ('f'): value = '\f'; break ;
					case ('r'): value = '\r'; break ;
					case ('0'): value = '\0'; break ;
					case ('\''): value = '\''; break ;
					default:
						error("[{}] invalid escape character constant", filePath);
						token_infoDump(&tok);
						return false;
				}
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
			tok.kind = TOKEN_VALUE;
			i++;
			
			StringView string = { .str = content + i, };

			while (content[i] != '"') {
				if (!content[i] || content[i] == '\n') {
					tok.info.length = (content + i) - tok.info.lineSV.str;
					error("[{}] unclosed string", filePath);
					token_infoDump(&tok);
					return false;
				}
				i++;
			}
			string.len = (content + i) - string.str;
			tok.info.length = string.len + 2;
			tok.value = any(string);
			i++;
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
	dynlist_destroy(lexer->tokens);
	allocator_free(lexer->allocator, lexer);
}
