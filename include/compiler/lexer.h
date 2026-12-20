#pragma once

#include "shic/io/file.h"
#include "compiler/token.h"

typedef struct {
	Allocator *allocator;
	Dynlist(Token) tokens;
	Dynlist(String) strings;
} Lexer;

Lexer *lexer_create(Allocator *allocator);
bool lexer_tokenize(Lexer *lexer, const File *file, const char *filePath);
void lexer_dump(const Lexer *lexer);
void lexer_destroy(Lexer *lexer);
