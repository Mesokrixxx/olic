#include "compiler/parser.h"
#include "shic/debug/log.h"
#include "shic/io/print.h"

static TokenKind peek(const Parser *parser, const Lexer *lexer) {
	return lexer->tokens[parser->idx].kind;
}

static const Token *consume(Parser *parser, const Lexer *lexer) {
	return &lexer->tokens[parser->idx++];
}

static const Token *expect(Parser *parser, const Lexer *lexer, TokenKind expected, const char *filePath) {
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

static Node *handleType(Parser *parser, const Lexer *lexer, const char *filePath) {
	Node *node = node_create(parser->allocator, NODE_TYPE);

	return node;
}

static Node *handleFn(Parser *parser, const Lexer *lexer, const char *filePath) {
	Node *node = node_create(parser->allocator, NODE_FN);

	const Token *tok = expect(parser, lexer, TOKEN_IDENT, filePath);
	if (!tok) {
		node_destroy(node);
		return nullptr;
	}

	node->fn.name = tok->ident;

	if (!expect(parser, lexer, TOKEN_LPAREN, filePath)) {
		node_destroy(node);
		return nullptr;
	}

	if (!expect(parser, lexer, TOKEN_RPAREN, filePath)) {
		node_destroy(node);
		return nullptr;
	}

	if (!expect(parser, lexer, TOKEN_COLON, filePath)) {
		node_destroy(node);
		return nullptr;
	}

	node->fn.returnType = handleType(parser, lexer, filePath);
	if (!node->fn.returnType) {
		node_destroy(node);
		return nullptr;
	}

	return node;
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
	while (true) {
		const Token *tok = consume(parser, lexer);
		
		Node *node = nullptr;
		switch (tok->kind) {
			case (TOKEN_FN):
				node = handleFn(parser, lexer, filePath);
				break ;

			case (TOKEN_NEWLINE):
				continue ;

			case (TOKEN_EOF):
				return true;

			default:
				error("[{}] expected fonction declaration",
					filePath);
				token_infoDump(tok);
				break ;
		}

		if (!node)
			return false;
		dynlist_pushBack(&parser->nodes, &node);
	}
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
