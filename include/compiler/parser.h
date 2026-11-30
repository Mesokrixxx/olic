#pragma once

#include "compiler/lexer.h"

typedef struct {
	Allocator *allocator;
} Parser;

Parser *parser_create(Allocator *allocator);
bool parser_parse(Parser *parser, const Lexer *lexer);
void parser_dump(const Parser *parser);
void parser_destroy(Parser *parser);
