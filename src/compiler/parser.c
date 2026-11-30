#include "compiler/parser.h"

Parser *parser_create(Allocator *allocator) {
	Parser *parser = allocator_alloc(allocator, sizeof(Parser));
	*parser = (Parser){
		.allocator = allocator,
	};

	return parser;
}

bool parser_parse(Parser *, const Lexer *) {
	return true;
}

void parser_dump(const Parser *) {

}

void parser_destroy(Parser *parser) {
	if (!parser)
		return ;
	allocator_free(parser->allocator, parser);
}
