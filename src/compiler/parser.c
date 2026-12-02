#include "compiler/parser.h"
#include "shic/debug/log.h"
#include "shic/io/print.h"

static TokenKind peek(const Parser *parser, const Lexer *lexer) {
	return lexer->tokens[parser->idx].kind;
}

static const Token *consume(Parser *parser, const Lexer *lexer) {
	return &lexer->tokens[parser->idx++];
}

static const Token *except(Parser *parser, const Lexer *lexer, TokenKind expected, const char *filePath) {
	const Token *tok = consume(parser, lexer);

	if (tok->kind != expected) {
		error("[{}] expected {}", 
			filePath, token_kindSV(expected));
		token_infoDump(tok);
		return nullptr;
	}

	return tok;
}

static bool skip(Parser *parser) {
	return parser->idx++, true;
}

Parser *parser_create(Allocator *allocator) {
	Dynlist(Node *) nodes;
	dynlist_init(allocator, &nodes);

	Parser *parser = allocator_alloc(allocator, sizeof(Parser));
	*parser = (Parser){
		.allocator = allocator,
		.nodes = nodes,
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
	dynlist_forEach(parser->nodes, it)
		node_destroy(*it.elem);
	dynlist_destroy(parser->nodes);
	allocator_free(parser->allocator, parser);
}
