#pragma once

#include "shic/io/file.h"
#include "compiler/token.h"

typedef struct {
	Allocator *allocator;
	const char *filePath;
	Dynlist(Token) tokens;
} Lexer;

Lexer *lexer_create(Allocator *allocator);
bool lexer_tokenize(Lexer *lexer, const File *file);
void lexer_dump(const Lexer *lexer);
void lexer_destroy(Lexer *lexer);
