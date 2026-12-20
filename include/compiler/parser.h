#pragma once

#include "compiler/lexer.h"
#include "compiler/node.h"

typedef struct {
	Allocator *allocator;
	Dynlist(Node *) nodes;
	Dynlist(String) tmpVars;
	u64 idx;
} Parser;

Parser *parser_create(Allocator *allocator);
bool parser_parse(Parser *parser, const Lexer *lexer, const char *filePath);
void parser_dump(const Parser *parser);
void parser_destroy(Parser *parser);
