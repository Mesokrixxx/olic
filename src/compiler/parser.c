#include "compiler/parser.h"
#include "shic/io/print.h"

Parser *parser_create(Allocator *allocator) {
	Parser *parser = allocator_alloc(allocator, sizeof(Parser));
	*parser = (Parser){
		.allocator = allocator,
	};

	return parser;
}

bool parser_parse(Parser *parser, const Lexer *lexer, const char *filePath) {
	
	return true;
}

void parser_dump(const Parser *parser) {
	dynlist_forEach(parser->nodes, it) {
		const Node *current = *it.elem;

		node_dump(current);
		print("\n");
	}
}

void parser_destroy(Parser *parser) {
	if (!parser)
		return ;
	allocator_free(parser->allocator, parser);
}
