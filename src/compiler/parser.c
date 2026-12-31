#include "compiler/parser.h"
#include "compiler/bindingpower.h"
#include "shic/debug/assert.h"
#include "shic/io/print.h"

#define parserError(tokptr, filePath, fmt, ...) do { \
		typeof(tokptr) _tokptr = (tokptr); \
		error("[{}:{}] " fmt, \
			filePath, _tokptr->info.line __VA_OPT__(,) __VA_ARGS__); \
		token_infoDump(_tokptr); \
	} while (0)

static TokenKind peek(const Parser *parser, const Lexer *lexer) {
	return lexer->tokens[parser->idx].kind;
}

static const Token *consume(Parser *parser, const Lexer *lexer) {
	return &lexer->tokens[parser->idx++];
}

static const Token *expect(Parser *parser, const Lexer *lexer, TokenKind expected, const char *filePath) {
	const Token *tok = consume(parser, lexer);

	if (tok->kind != expected) {
		parserError(tok, filePath, "expected {}", token_kindSV(expected));
		return nullptr;
	}

	return tok;
}

static bool skip(Parser *parser) {
	return parser->idx++, true;
}

static void skipNewlines(Parser *parser, const Lexer *lexer) {
	while (peek(parser, lexer) == TOKEN_NEWLINE)
		skip(parser);
}

static StringView parserTmpVar(Parser *parser) {
	static u64 i;

	String buf;
	string_init(parser->allocator, &buf, nullptr, 32);
	sprint(&buf, "${}", i++);
	dynlist_pushBack(&parser->tmpVars, &buf);
	return (StringView){ .str = buf, .len = string_length(buf) };
}

static bool isOpEndOfExpr(TokenKind op) {
	return 
		op == TOKEN_EOF || op == TOKEN_NEWLINE 
		|| op == TOKEN_RPAREN || op == TOKEN_COMMA
		|| op == TOKEN_RCBRACKET || op == TOKEN_LCBRACKET
		|| op == TOKEN_RBRACKET || op == TOKEN_VARIADIC;
}

static bool isTokenEndOfStatement(TokenKind kind) {
	return 
		kind == TOKEN_EOF || kind == TOKEN_NEWLINE
		|| kind == TOKEN_RCBRACKET;
}

static Node *handleType(Parser *parser, const Lexer *lexer, const char *filePath);
static Node *handleExpression(Parser *parser, const Lexer *lexer, const char *filePath);

static bool handleCallArgs(Parser *parser, const Lexer *lexer, Node *dest, const char *filePath) {
	do {
		Node *arg = handleExpression(parser, lexer, filePath);
		if (!arg)
			return false;	
		dynlist_pushBack(&dest->call.args, &arg);
	} while (peek(parser, lexer) == TOKEN_COMMA && skip(parser));
	if (!expect(parser, lexer, TOKEN_RPAREN, filePath))
		return false;
	return true;
}

static bool parseRunary(Parser *parser, const Lexer *lexer, Node *dest, const char *filePath) {
	const Token *tok = consume(parser, lexer);

	switch (tok->kind) {
		case (TOKEN_LPAREN):
			Node *caller = node_create(dest->allocator, NODE_INVALID);

			Dynlist(Node *) args;
			dynlist_init(dest->allocator, &args);

			*caller = *dest;
			dest->kind = NODE_CALL;
			dest->call = (NodeCall){
				.caller = caller,
				.args = args,
			};

			if (peek(parser, lexer) != TOKEN_RPAREN) {
				if (!handleCallArgs(parser, lexer, dest, filePath))
					return false;
			}
			else
				skip(parser);
			break ;

		case (TOKEN_LBRACKET):
			Node *fromLCB = node_create(dest->allocator, NODE_INVALID);

			*fromLCB = *dest;
			dest->kind = NODE_ACCESS;
			dest->access = (NodeAccess){
				.kind = NODEACCESS_DYN_INDEX,
				.from = fromLCB,
			};

			Node *index; 
			if (peek(parser, lexer) == TOKEN_VARIADIC) {
				skip(parser);
				
				index = handleExpression(parser, lexer, filePath);
				if (!index)
					return false;
				
				dest->kind = NODE_REST;
				dest->rest = (NodeRest){
					.kind = NODEREST_DYN_INDEX,
					.from = fromLCB,
					.dynIndex = {
						.end = index,
					}
				};
			}

			else {
				index = handleExpression(parser, lexer, filePath);
				if (!index)
					return false;
			}

			if (peek(parser, lexer) == TOKEN_VARIADIC) {
				tok = consume(parser, lexer);
				if (dest->kind == NODE_REST) {
					parserError(tok, filePath, "variadic is only allowed once in array slice");
					return false;
				}
				
				dest->kind = NODE_REST;
				dest->rest = (NodeRest){
					.kind = NODEREST_DYN_INDEX,
					.from = fromLCB,
					.dynIndex = {
						.start = index,
					}
				};

				if (peek(parser, lexer) != TOKEN_RBRACKET) {
					Node *rindex = handleExpression(parser, lexer, filePath);
					if (!rindex)
						return false;

					dest->rest.dynIndex.end = rindex;					
				}

				else {
					skip(parser);
					break ;
				}
			}

			else if (dest->kind != NODE_REST)
				dest->access.dynIndex = index;

			if (!expect(parser, lexer, TOKEN_RBRACKET, filePath))
				return false;
			break ;

		case (TOKEN_AS):
			Node *expr = node_create(dest->allocator, NODE_INVALID);
			
			*expr = *dest;
			dest->kind = NODE_CAST;
			dest->cast = (NodeCast){
				.expr = expr,
			};

			dest->cast.type = handleType(parser, lexer, filePath);
			if (!dest->cast.type)
				return false;
			break ;

		case (TOKEN_INC):
		case (TOKEN_DEC):
			Node *unaryExpr = node_create(dest->allocator, NODE_INVALID);
			
			*unaryExpr = *dest;
			dest->kind = NODE_RUNARY;
			dest->unary = (NodeUnary){
				.op = tok->kind,
				.expr = unaryExpr,
			};
			break ;

		case (TOKEN_DOT):
			Node *fromDot = node_create(parser->allocator, NODE_INVALID);

			*fromDot = *dest;
			dest->kind = NODE_ACCESS;
			dest->access = (NodeAccess){
				.kind = NODEACCESS_NAME,
				.from = fromDot,
			};

			tok = expect(parser, lexer, TOKEN_IDENT, filePath);
			if (!tok)
				return false;
			dest->access.name = tok->ident;
			break ;

		default:
			unreachable();
	}
	
	return true;
}

static bool parseValue(Parser *parser, const Lexer *lexer, const char *filePath, const Token *tok, Node *dest, bool isConst);

static bool parseStructValue(Parser *parser, const Lexer *lexer, const char *filePath, Node *dest, bool isConst) {
	Dynlist(NodeValueStructValue) strctValues;
	dynlist_init(parser->allocator, &strctValues);

	dest->kind = NODE_VALUE;
	dest->value = (NodeValue){
		.kind = NODEVALUE_STRUCT,
		.strct = {
			.values = strctValues,
		}
	};

	bool namedValues = false;

	do {
		NodeValueStructValue value = { 0 };
		
		skipNewlines(parser, lexer);
		switch (peek(parser, lexer)) {
			case (TOKEN_IDENT):	
				if (lexer->tokens[parser->idx + 1].kind != TOKEN_COLON)
					goto deflt;	
			
				if (!namedValues && dynlist_size(dest->value.strct.values)) {
					parserError(consume(parser, lexer), filePath, "can't mix named members and positional members for struct value");
					return false;
				}					
				value.memberName = consume(parser, lexer)->ident;
				skip(parser);
				namedValues = true;
				break ;

			case (TOKEN_VARIADIC):
				if (!namedValues && dynlist_size(dest->value.strct.values)) {
					parserError(consume(parser, lexer), filePath, "can't mix named members and positional members for struct value");
					return false;
				}

				if (dest->value.strct.hasSpread) {
					parserError(consume(parser, lexer), filePath, "... is only allowed once in struct value");
					return false;
				}

				skip(parser);
				namedValues = true;
				value.isSpread = true;
				dest->value.strct.hasSpread = true;
				break ;

			case (TOKEN_RCBRACKET):
				if (dynlist_size(dest->value.strct.values))
					goto closed;
				parserError(consume(parser, lexer), filePath, "empty struct value");
				return false;

			default:
deflt:;
				if (namedValues) {
					parserError(consume(parser, lexer), filePath, "can't mix named members and positional members for struct value");
					return false;
				}		
				break ;
		}
		
		if (!isConst) {
			value.value = handleExpression(parser, lexer, filePath);
			if (!value.value)
				return false;
		}

		else {
			value.value = node_create(parser->allocator, NODE_INVALID);
			value.value->token = consume(parser, lexer);
			if (!parseValue(parser, lexer, filePath, value.value->token, value.value, true)) {
				node_destroy(value.value);
				return false;
			}
		}

		dynlist_pushBack(&dest->value.strct.values, &value);
	} while (peek(parser, lexer) == TOKEN_COMMA && skip(parser));
	skipNewlines(parser, lexer);
closed:;
	if (!expect(parser, lexer, TOKEN_RCBRACKET, filePath))
		return false;
	return true;
}

static bool identIsArrayType(Parser *parser, const Lexer *lexer) {
	return lexer->tokens[parser->idx].kind == TOKEN_LBRACKET 
		&& (lexer->tokens[parser->idx + 1].kind == TOKEN_RBRACKET
			|| lexer->tokens[parser->idx + 1].kind == TOKEN_STAR); 
}

static bool _handleType(Parser *parser, const Lexer *lexer, Node *dst, const char *filePath);
static bool prattParse(Parser *parser, const Lexer *lexer, const char *filePath, Node *dest, u8 minBp);

static bool parseValue(Parser *parser, const Lexer *lexer, const char *filePath, const Token *tok, Node *dest, bool isConst) {
	switch (tok->kind) {
		case (TOKEN_VALUE):
			dest->kind = NODE_VALUE;
			dest->value = (NodeValue){
				.kind = NODEVALUE_DIRECT,
				.direct = dest->token->value,
			};
			return true;

		case (TOKEN_IDENT):
			if (identIsArrayType(parser, lexer)) {
				if (isConst) {
					parserError(tok, filePath, "expecting constant value");
					return false;
				}

				parser->idx--;
				dest->kind = NODE_TYPE;
				if (!_handleType(parser, lexer, dest, filePath))
					return false;
				return true;
			}
			dest->kind = NODE_VAR;
			dest->var = dest->token->ident;
			return true;

		case (TOKEN_LPAREN):
			if (!isConst) {
				if (!prattParse(parser, lexer, filePath, dest, 0))
					return false;
			}

			else {
				dest->token = consume(parser, lexer);
				if (!parseValue(parser, lexer, filePath, dest->token, dest, true))
					return false;
			}

			if (peek(parser, lexer) == TOKEN_COMMA) {
				skip(parser);
				Dynlist(Node *)values;
				dynlist_init(parser->allocator, &values);

				Node *value = 
					node_create(parser->allocator, NODE_INVALID);
				*value = *dest;

				dest->kind = NODE_VALUE;
				dest->value = (NodeValue){
					.kind = NODEVALUE_TUPLE,
					.tuple = {
						.values = values,
					}
				};
				dynlist_pushBack(&dest->value.tuple.values, &value);
				do {
					if (!isConst) {
						value = handleExpression(parser, lexer, filePath);
						if (!value)
							return false;
					}
					else {
						value = node_create(parser->allocator, NODE_INVALID);
						value->token = consume(parser, lexer);
						if (!parseValue(parser, lexer, filePath, value->token, value, true)) {
							node_destroy(value);
							return false;
						}
					}
					dynlist_pushBack(&dest->value.tuple.values, &value);
				} while (peek(parser, lexer) == TOKEN_COMMA && skip(parser));
			}
			
			else if (isConst) {
				parserError(tok, filePath, "expecting constant tuple value");
				return false;
			}
			
			if (!expect(parser, lexer, TOKEN_RPAREN, filePath))
				return false;
			return true;

		case (TOKEN_LBRACKET):
			Dynlist(Node *) arrValues;
			dynlist_init(parser->allocator, &arrValues);

			dest->kind = NODE_VALUE;
			dest->value = (NodeValue){
				.kind = NODEVALUE_ARRAY,
				.array = {
					.values = arrValues,
				}
			};

			if (peek(parser, lexer) != TOKEN_RBRACKET) {
				do {
					Node *value;
					if (!isConst) {
						value = handleExpression(parser, lexer, filePath);
						if (!value)
							return false;
					}
					else {
						value = node_create(parser->allocator, NODE_INVALID);
						value->token = consume(parser, lexer);
						if (!parseValue(parser, lexer, filePath, value->token, value, true)) {
							node_destroy(value);
							return false;
						}
					}
					dynlist_pushBack(&dest->value.array.values, &value);
				} while (peek(parser, lexer) == TOKEN_COMMA && skip(parser));
				if (!expect(parser, lexer, TOKEN_RBRACKET, filePath))
					return false;
			}
			else
				skip(parser);
			return true;

		case (TOKEN_UNION):
		case (TOKEN_LCBRACKET):
			bool isUnion = tok->kind == TOKEN_UNION;

			if (isUnion && isConst) {
				parserError(tok, filePath, "union keyword is only allowed to define types");
				return false;
			}

			if (isUnion) {
				dest->kind = NODE_TYPE;
				if (!_handleType(parser, lexer, dest, filePath))
					return false;
				dest->type.strct.isUnion = true;
			}
			else if (!parseStructValue(parser, lexer, filePath, dest, isConst))
				return false;
			return true;

		default:
			parserError(tok, filePath, "expected value");
			return false;
	}
}

static bool parseMatchBranch(Parser *parser, const Lexer *lexer, const char *filePath, NodeMatchBranch *branch) {
	do {
		NodeMatchPattern pattern = {
			.kind = NODEMATCH_WILDCARD
		};

		switch (peek(parser, lexer)) {
			case (TOKEN_WILDCARD):
				skip(parser);
				break ;

			case (TOKEN_VARIADIC):
				pattern.kind = NODEMATCH_RANGE;
				skip(parser);

			default:
				Node *value = node_create(parser->allocator, NODE_INVALID);

				value->token = consume(parser, lexer);
				if (!parseValue(parser, lexer, filePath, value->token, value, true)) {
					node_destroy(value);
					return false;
				}

				if (peek(parser, lexer) == TOKEN_VARIADIC) {
					const Token *tok = consume(parser, lexer);

					if (pattern.kind == NODEMATCH_RANGE) {
						parserError(tok, filePath, ".. is only allowed once in range expression");
						node_destroy(value);
						return false;
					}

					pattern.kind = NODEMATCH_RANGE;
					pattern.range.start = value;

					TokenKind next = peek(parser, lexer);
					if (next != TOKEN_COLON && next != TOKEN_BOR) {
						pattern.range.end = node_create(parser->allocator, NODE_INVALID);
						pattern.range.end->token = consume(parser, lexer);
						if (!parseValue(parser, lexer, filePath, pattern.range.end->token, pattern.range.end, true)) {
							node_destroy(pattern.range.end);
							node_destroy(pattern.range.start);
							return false;
						}
					}
				}

				else if (pattern.kind == NODEMATCH_RANGE)
					pattern.range.end = value;

				else {
					pattern.kind = NODEMATCH_EXPR;
					pattern.expr = value;
				}
				break ;
		}
		dynlist_pushBack(&branch->patterns, &pattern);

		if (pattern.kind == NODEMATCH_WILDCARD && peek(parser, lexer) != TOKEN_COLON) {
			parserError(consume(parser, lexer), filePath, "wildcard can't be mixed in pattern");
			return false;
		}
	} while (peek(parser, lexer) == TOKEN_BOR && skip(parser));

	if (!expect(parser, lexer, TOKEN_COLON, filePath))
		return false;

	branch->value = handleExpression(parser, lexer, filePath);
	if (!branch->value)
		return false;
	return true;
}

static bool parseMatch(Parser *parser, const Lexer *lexer, const char *filePath, Node *dest) {
	Dynlist(NodeMatchBranch) branches;
	dynlist_init(parser->allocator, &branches);
	
	dest->kind = NODE_MATCH;
	dest->match = (NodeMatch){
		.branches = branches,
	};

	Node *matchVal = handleExpression(parser, lexer, filePath);
	if (!matchVal)
		return false;
	dest->match.matchValue = matchVal;

	if (!expect(parser, lexer, TOKEN_LCBRACKET, filePath))
		return false;

	bool foundWildcard = false;
	do {
		skipNewlines(parser, lexer);
		if (peek(parser, lexer) == TOKEN_RCBRACKET && dynlist_size(dest->match.branches))
			break ;

		if (foundWildcard) {
			parserError(consume(parser, lexer), filePath, "match expression wildcard pattern can't be followed by another pattern");
			return false;
		}

		Dynlist(NodeMatchPattern) patterns;
		dynlist_init(parser->allocator, &patterns);

		NodeMatchBranch branch = {
			.patterns = patterns,
		};

		if (!parseMatchBranch(parser, lexer, filePath, &branch)) {
			dynlist_forEach(branch.patterns, it) {
				NodeMatchPattern *current = it.elem;

				switch (current->kind) {
					case (NODEMATCH_EXPR):
						node_destroy(current->expr);
						break ;

					case (NODEMATCH_RANGE):
						node_destroy(current->range.start);
						node_destroy(current->range.end);
						break ;
					
					default:
						break ;
				}
			}
			dynlist_destroy(branch.patterns);
			return false;
		}

		dynlist_pushBack(&dest->match.branches, &branch);

		if (branch.patterns[dynlist_size(branch.patterns) - 1].kind == NODEMATCH_WILDCARD)
			foundWildcard = true;
	} while (peek(parser, lexer) == TOKEN_COMMA && skip(parser));

	skipNewlines(parser, lexer);
	if (!expect(parser, lexer, TOKEN_RCBRACKET, filePath))
		return false;
	return true;
}

static bool prattParse(Parser *parser, const Lexer *lexer, const char *filePath, Node *dest, u8 minBp) {
	const Token *tok = consume(parser, lexer);

	Node lnode = { .allocator = dest->allocator, .token = tok };
	switch (tok->kind) {
		case (TOKEN_VALUE):
		case (TOKEN_IDENT):
		case (TOKEN_LPAREN):
		case (TOKEN_LBRACKET):
		case (TOKEN_LCBRACKET):
		case (TOKEN_UNION):
			if (!parseValue(parser, lexer, filePath, tok, &lnode, false)) {
				node_destroyInner(&lnode);
				return false;
			}
			break ;

		case (TOKEN_FN):
			lnode.kind = NODE_TYPE;
			if (!_handleType(parser, lexer, &lnode, filePath))
				return false;
			break ;

		case (TOKEN_MATCH):
			if (!parseMatch(parser, lexer, filePath, &lnode)) {
				node_destroyInner(&lnode);
				return false;
			}
			break ;

		default:
			BindingPower bp = bindingpower_prefix(lnode.token->kind);
			if (bp.right) {
				Node rnode = { .allocator = parser->allocator };
				if (!prattParse(parser, lexer, filePath, &rnode, bp.right)) {
					node_destroyInner(&lnode);
					return false;
				}

				Node *rnode_ptr = node_create(parser->allocator, NODE_INVALID);
				*rnode_ptr = rnode;

				lnode.kind = NODE_LUNARY;
				lnode.unary = (NodeUnary){
					.op = lnode.token->kind,
					.expr = rnode_ptr
				};
				break ;
			}

			parserError(lnode.token, filePath, "expected expression");
			return false;
	}

	while (true) {
		TokenKind op = peek(parser, lexer);
		if (isOpEndOfExpr(op))
			break ;

		BindingPower bp = bindingpower_postfix(op);
		if (bp.left) {
			if (bp.left < minBp)
				break ;

			if (!parseRunary(parser, lexer, &lnode, filePath)) {
				node_destroyInner(&lnode);
				return false;
			}
			continue ;
		}

		bp = bindingpower_infix(op);
		if (!bp.left) {
			parserError(consume(parser, lexer), filePath, 
				"unknown operator");
			node_destroyInner(&lnode);
			return false;
		}

		if (bp.left < minBp)
			break ;

		skip(parser);
		
		Node rnode = { .allocator = dest->allocator };
		if (!prattParse(parser, lexer, filePath, &rnode, bp.right)) {
			node_destroyInner(&lnode);
			return false;
		}

		Node *lnode_ptr = node_create(parser->allocator, NODE_INVALID);
		Node *rnode_ptr = node_create(parser->allocator, NODE_INVALID);

		*lnode_ptr = lnode;
		*rnode_ptr = rnode;
		
		lnode.kind = NODE_BINARY,
		lnode.binary = (NodeBinary){
			.op = op,
			.left = lnode_ptr,
			.right = rnode_ptr
		};
	}

	*dest = lnode;
	return true;
}

static Node *handleExpression(Parser *parser, const Lexer *lexer, const char *filePath) {
	Node *node = node_create(parser->allocator, NODE_INVALID);

	if (!prattParse(parser, lexer, filePath, node, 0)) {
		node_destroy(node);
		return nullptr;
	}

	return node;
}

static Node *nodeTypeAuto(Parser *parser) {
	Node *node = node_create(parser->allocator, NODE_TYPE);

	node->type = (NodeType){
		.kind = NODETYPE_AUTO,
	};
	return node;
}

static bool handleTypeDirectOrArray(Parser *parser, const Lexer *lexer, Node *dst, const char *filePath) {
	const Token *tok = consume(parser, lexer);

	dst->type = (NodeType){
		.kind = NODETYPE_DIRECT,
		.directName = tok->ident,
	};
	dst->token = tok;

	switch (peek(parser, lexer)) {
		case (TOKEN_LBRACKET):
			do {
				bool isRaw = false;

				skip(parser);
				if (peek(parser, lexer) == TOKEN_STAR) {
					skip(parser);
					isRaw = true;
				}
				if (!expect(parser, lexer, TOKEN_RBRACKET, filePath))
					return false;
				
				Node *node = 
					node_create(parser->allocator, NODE_INVALID);
				*node = *dst;
				dst->type = (NodeType){
					.kind = isRaw ? NODETYPE_ARRAY_RAW : NODETYPE_ARRAY,
					.array = {
						.elemType = node,
					}
				};
			} while (peek(parser, lexer) == TOKEN_LBRACKET);
			break ;

		case (TOKEN_LPAREN):
			skip(parser);
			Dynlist(Node *) args;
			dynlist_init(parser->allocator, &args);	

			Node *node = 
				node_create(parser->allocator, NODE_VAR);
			node->var = dst->type.directName;
			node->token = dst->token;

			dst->kind = NODE_CALL;
			dst->call = (NodeCall){
				.caller = node,
				.args = args,
			};
			if (!handleCallArgs(parser, lexer, dst, filePath))
				return false;
			break ;

		default:
			break ;
	}

	return true;
}

static bool handleTypeFn(Parser *parser, const Lexer *lexer, Node *dst, const char *filePath) {
	Dynlist(Node *) fnArgs;
	dynlist_init(parser->allocator, &fnArgs);

	dst->type = (NodeType){
		.kind = NODETYPE_FN,
		.fn = {
			.args = fnArgs,
		}
	};

	if (!expect(parser, lexer, TOKEN_LPAREN, filePath))
		return false;
	
	if (peek(parser, lexer) != TOKEN_RPAREN) {
		bool isMut = false;

		if (peek(parser, lexer) == TOKEN_MUT) {
			skip(parser);
			isMut = true;
		}
		dst->type.fn.retType = handleType(parser, lexer, filePath);
		if (!dst->type.fn.retType)
			return false;
		dst->type.fn.retType->isMutable = isMut;

		if (!expect(parser, lexer, TOKEN_RPAREN, filePath))
			return false;
	}
	else {
		skip(parser);
		dst->type.fn.retType = 
			node_create(parser->allocator, NODE_TYPE);
		dst->type.fn.retType->type.kind = NODETYPE_DIRECT;
		dst->type.fn.retType->type.directName = STRINGVIEW("none");
	}

	if (!expect(parser, lexer, TOKEN_LPAREN, filePath))
		return false;

	if (peek(parser, lexer) != TOKEN_RPAREN) {
		do {
			bool isMut = false;
			if (peek(parser, lexer) == TOKEN_MUT) {
				isMut = true;
				skip(parser);
			}

			Node *argType = handleType(parser, lexer, filePath);
			if (!argType)
				return false;
			argType->isMutable = isMut;
			dynlist_pushBack(&dst->type.fn.args, &argType);
		} while (peek(parser, lexer) == TOKEN_COMMA && skip(parser));
		if (!expect(parser, lexer, TOKEN_RPAREN, filePath))
			return false;
	}
	else
		skip(parser);
	return true;
}

static bool handleTypeStruct(Parser *parser, const Lexer *lexer, Node *dst, const char *filePath) {
	Dynlist(NodeTypeStructMember) members;
	dynlist_init(parser->allocator, &members);

	dst->type = (NodeType){
		.kind = NODETYPE_STRUCT,
		.strct = {
			.members = members, 
		}
	};

	do {
		skipNewlines(parser, lexer);

		NodeTypeStructMember member = { 0 };
		
		const Token *tok = consume(parser, lexer);
		if (tok->kind == TOKEN_RCBRACKET) {
			if (dynlist_size(dst->type.strct.members))
				goto closed;
			parserError(tok, filePath, "empty struct type");
			return false;
		}
		if (tok->kind != TOKEN_IDENT)
			return false;
		member.name = tok->ident;
		if (peek(parser, lexer) == TOKEN_COLON) {
			skip(parser);
			member.type = handleType(parser, lexer, filePath);
			if (!member.type)
				return false;
		}
		else
			member.type = nodeTypeAuto(parser);
		dynlist_pushBack(&members, &member);
	} while (peek(parser, lexer) == TOKEN_COMMA && skip(parser));
	
	skipNewlines(parser, lexer);
closed:;
	if (!expect(parser, lexer, TOKEN_RCBRACKET, filePath))
		return false;

	return true;
}

static bool handleTypeTuple(Parser *parser, const Lexer *lexer, Node *dst, const char *filePath) {
	Dynlist(Node *) types;
	dynlist_init(parser->allocator, &types);
	
	dst->type = (NodeType){
		.kind = NODETYPE_TUPLE,
		.tuple = {
			.types = types,
		}
	};

	do {
		skipNewlines(parser, lexer);
		Node *type = handleType(parser, lexer, filePath);
		if (!type)
			return false;
		dynlist_pushBack(&dst->type.tuple.types, &type);
	} while (peek(parser, lexer) == TOKEN_COMMA && skip(parser));
	skipNewlines(parser, lexer);
	if (!expect(parser, lexer, TOKEN_RPAREN, filePath))
		return false;
	return true;
}

static bool handleTypeEnum(Parser *parser, const Lexer *lexer, Node *dst, const char *filePath) {
	Dynlist(NodeTypeEnumMember) members;
	dynlist_init(parser->allocator, &members);

	dst->type = (NodeType){
		.kind = NODETYPE_ENUM,
		.enm = {
			.members = members,
		}
	};

	Node *membersType;
	if (peek(parser, lexer) == TOKEN_COLON) {
		skip(parser);
		
		membersType = handleType(parser, lexer, filePath);
		if (!membersType)
			return false;
	}
	else
		membersType = nodeTypeAuto(parser);
	dst->type.enm.membersType = membersType;

	if (!expect(parser, lexer, TOKEN_LCBRACKET, filePath))
		return false;

	Any lastInt = any(0);
	do {
		NodeTypeEnumMember member = { 0 };

		const Token *tok = expect(parser, lexer, TOKEN_IDENT, filePath);
		if (!tok)
			return false;

		member.name = tok->ident;
		if (peek(parser, lexer) == TOKEN_ASSIGN) {
			skip(parser);
			
			member.value = handleExpression(parser, lexer, filePath);
			if (!member.value)
				return false;

			if (member.value->kind != NODE_VALUE 
					|| member.value->value.kind != NODEVALUE_DIRECT
					|| !any_isInteger(member.value->value.direct)) {
				parserError(member.value->token, filePath, "enum member value isn't a constant integer");
				return false;
			}

			Any valAny = member.value->value.direct;

			lastInt = any(any_isSignedInt(valAny) ? valAny.signedInt + 1 : valAny.unsignedInt + 1);
		}

		else {
			member.value = node_create(parser->allocator, NODE_VALUE);
			member.value->value.kind = NODEVALUE_DIRECT;
			member.value->value.direct = 
				any(any_isSignedInt(lastInt) 
					? lastInt.signedInt++ 
					: lastInt.unsignedInt++);
		}

		member.value->value.direct.kind = 
			any_numberSmallestType(member.value->value.direct);
		dynlist_pushBack(&dst->type.enm.members, &member);
	} while (peek(parser, lexer) == TOKEN_COMMA && skip(parser));

	if (!expect(parser ,lexer, TOKEN_RCBRACKET, filePath))
		return false;
	return true;
}

static bool _handleType(Parser *parser, const Lexer *lexer, Node *dst, const char *filePath) {
	bool isUnion = false;

	const Token *tok = nullptr;
	switch (peek(parser, lexer)) {
		case (TOKEN_IDENT):
			if (!handleTypeDirectOrArray(parser, lexer, dst, filePath))
				return false;
			break ;

		case (TOKEN_FN):
			tok = consume(parser, lexer);
			if (!handleTypeFn(parser, lexer, dst, filePath))
				return false;
			break ;

		case (TOKEN_UNION):
			isUnion = true;
			tok = consume(parser, lexer);
			if (peek(parser, lexer) != TOKEN_LCBRACKET) {
				parserError(tok, filePath, "expected struct definition after union keyword");
				return false;
			}

		case (TOKEN_LCBRACKET):
			tok = consume(parser, lexer);
			if (!handleTypeStruct(parser, lexer, dst, filePath))
				return false;
			dst->type.strct.isUnion = isUnion;
			break ;

		case (TOKEN_LPAREN):
			tok = consume(parser, lexer);
			if (!handleTypeTuple(parser, lexer, dst, filePath))
				return false;
			break ;

		case (TOKEN_ENUM):
			tok = consume(parser, lexer);
			if (!handleTypeEnum(parser, lexer, dst, filePath))
				return false;
			break ;

		default:
			parserError(consume(parser, lexer), filePath, 
				"expected type definition");
			return false;
	}

	if (tok)
		dst->token = tok;

	if (peek(parser, lexer) == TOKEN_BAND) {
		skip(parser);
		
		Node *node = node_create(parser->allocator, NODE_TYPE);
		*node = *dst;

		dst->kind = NODE_TYPE;
		dst->type = (NodeType){
			.kind = NODETYPE_REF,
			.ref = {
				.type = node
			}
		};
	}
	
	return true;
}

static Node *handleType(Parser *parser, const Lexer *lexer, const char *filePath) {
	Node *node = node_create(parser->allocator, NODE_TYPE);
	
	if (!_handleType(parser, lexer, node, filePath)) {
		node_destroy(node);
		return nullptr;
	}
	return node;
}

static bool handleLetStructMembers(Parser *parser, const Lexer *lexer, Node *block, const char *filePath) {
	Dynlist(Node *) letNodes;
	dynlist_init(parser->allocator, &letNodes);

	Dynlist(StringView) memberNames;
	dynlist_init(parser->allocator, &memberNames);

	bool ret = true;
	do {
		Node *node = node_create(parser->allocator, NODE_LET);

		skipNewlines(parser, lexer);
		
		if (peek(parser, lexer) == TOKEN_MUT) {
			skip(parser);
			node->let.isMutable = true;
		}

		const Token *tok = expect(parser, lexer, TOKEN_IDENT, filePath);
		if (!tok) {
			node_destroy(node);
			ret = false;
			goto end;
		}
		node->token = tok;

		StringView accessing = tok->ident;

		if (peek(parser, lexer) == TOKEN_COLON) {
			skip(parser);
			tok = expect(parser, lexer, TOKEN_IDENT, filePath);
			if (!tok) {
				node_destroy(node);
				ret = false;
				goto end;
			}
			node->let.name = tok->ident;
		}
		else
			node->let.name = accessing;

		Node *memberType;
		if (peek(parser, lexer) == TOKEN_BAND) {
			skip(parser);
			memberType = node_create(parser->allocator, NODE_TYPE);
			memberType->type = (NodeType){
				.kind = NODETYPE_REF,
				.ref = {
					.type = nodeTypeAuto(parser),
				}
			};
		}
		else
			memberType = nodeTypeAuto(parser);
		
		node->let.type = memberType;
		dynlist_pushBack(&letNodes, &node);
		dynlist_pushBack(&memberNames, &accessing);
	} while (peek(parser, lexer) == TOKEN_COMMA && skip(parser));
	skipNewlines(parser, lexer);
	if (!expect(parser, lexer, TOKEN_RCBRACKET, filePath)) {
		ret = false;
		goto end;
	}

	if (!expect(parser, lexer, TOKEN_ASSIGN, filePath)) {
		ret = false;
		goto end;
	}

	Node *expr = handleExpression(parser, lexer, filePath);
	if (!expr) {
		ret = false;
		goto end;
	}

	Node *storedExpr = node_create(parser->allocator, NODE_LET);
	storedExpr->let = (NodeLet){
		.name = parserTmpVar(parser),
		.type = nodeTypeAuto(parser),
		.expr = expr,
		.isPattern = true,
		.pattern = {
			.kind = NODELET_PATTERN_STRUCT,
		}
	};

	dynlist_pushBack(&block->block.nodes, &storedExpr);
	dynlist_forEach(letNodes, it) {
		Node *node = *it.elem;
		
		Node *fromVar = node_create(parser->allocator, NODE_VAR);
		fromVar->var = storedExpr->let.name;

		node->let.expr = node_create(parser->allocator, NODE_ACCESS);
		node->let.expr->token = node->token;
		node->let.expr->access = (NodeAccess){
			.kind = NODEACCESS_NAME,
			.from = fromVar,
			.name = memberNames[it.idx]
		};
		dynlist_pushBack(&block->block.nodes, &node);
	}

end:
	dynlist_destroy(memberNames);
	if (!ret) {
		dynlist_forEach(letNodes, it)
			node_destroy(*it.elem);
	}
	dynlist_destroy(letNodes);
	return ret;
}

static bool handleLetTuple(Parser *parser, const Lexer *lexer, Node *block, const char *filePath) {
	typedef struct {
		Node *target;
		u64 idx;
		bool afterVariadic;
		bool isRest;
		bool isMut;
		bool isRef;
	} TmpNode;
	
	Dynlist(TmpNode) letNodes;
	dynlist_init(parser->allocator, &letNodes);

	u64 idx = 0;
	u64 before = 0;
	u64 after = 0;
	bool seenVariadic = false;

	bool ret = true;
	do {
		bool isMut = peek(parser, lexer) == TOKEN_MUT && skip(parser);

		const Token *tok = consume(parser, lexer);
		switch (tok->kind) {
			case (TOKEN_VARIADIC):
				if (seenVariadic) {
					parserError(tok, filePath, "variadic is allowed only once in tuple");
					ret = false;
					goto end;
				}
				seenVariadic = true;
				if (peek(parser, lexer) == TOKEN_IDENT) {
					tok = consume(parser, lexer);

					Node *target = node_create(parser->allocator, NODE_LET);
					target->token = tok;
					target->let.name = tok->ident;
					target->let.isMutable = isMut;

					TmpNode restNode = {
						.target = target,
						.isRest = true,
						.isRef = peek(parser, lexer) == TOKEN_BAND && skip(parser)
					};
					dynlist_pushBack(&letNodes, &restNode);
				}
				continue ;

			case (TOKEN_WILDCARD):
				idx++;
				if (seenVariadic)
					after++;
				else
					before++;
				continue ;

			case (TOKEN_IDENT):
				break ;

			default:
				parserError(tok, filePath, "expected identifier");
				ret = false;
				goto end;
		}

		TmpNode node = {
			.target = node_create(parser->allocator, NODE_LET),
			.idx = idx,
			.afterVariadic = seenVariadic,
			.isRef = peek(parser, lexer) == TOKEN_BAND && skip(parser),
		};
		
		node.target->token = tok;
		node.target->let.name = tok->ident;
		node.target->let.isMutable = isMut;

		dynlist_pushBack(&letNodes, &node);
		
		if (seenVariadic)
			after++;
		else
		 	before++;
		idx++;
	} while (peek(parser, lexer) == TOKEN_COMMA && skip(parser));
	if (!expect(parser, lexer, TOKEN_RPAREN, filePath)) {
		ret = false;
		goto end;
	}

	if (peek(parser, lexer) == TOKEN_COLON) {
		if (seenVariadic) {
			parserError(consume(parser, lexer), filePath, "type precision on variadic tuple destructuration is unauthorized");
			ret = false;
			goto end;
		}

		skip(parser);

		Node *type = handleType(parser, lexer, filePath);
		if (!type) {
			ret = false;
			goto end;
		}

		if (type->type.kind != NODETYPE_TUPLE) {
			parserError(type->token, filePath, "expected tuple type");
			node_destroy(type);
			ret = false;
			goto end;
		}

		if (idx != dynlist_size(type->type.tuple.types)) {
			parserError(type->token, filePath, "tuple size doesn't match expected type");
			node_destroy(type);
			ret = false;
			goto end;
		}

		dynlist_forEach(letNodes, it)
			it.elem->target->let.type = type->type.tuple.types[it.elem->idx];
		dynlist_destroy(type->type.tuple.types);
		type->type.tuple.types = nullptr;
	}
	else {
		dynlist_forEach(letNodes, it) {
			TmpNode *current = it.elem;

			if (current->isRef) {
				current->target->let.type = node_create(parser->allocator, NODE_TYPE);
				current->target->let.type->type = (NodeType){
					.kind = NODETYPE_REF,
					.ref = {
						.type = nodeTypeAuto(parser),
					}
				};
			}
			else
				current->target->let.type = nodeTypeAuto(parser);
		}
	}

	if (peek(parser, lexer) != TOKEN_ASSIGN)
		goto end;

	const Token *tok = consume(parser, lexer);

	Node *expr = handleExpression(parser, lexer, filePath);
	if (!expr) {
		ret = false;
		goto end;
	}

	Node *storedExpr = node_create(parser->allocator, NODE_LET);
	storedExpr->token = tok;
	storedExpr->let = (NodeLet){
		.name = parserTmpVar(parser),
		.type = nodeTypeAuto(parser),
		.expr = expr,
		.isPattern = true
	};

	dynlist_pushBack(&block->block.nodes, &storedExpr);
	
	u64 totalSlots = before + after;
	dynlist_forEach(letNodes, it) {
		TmpNode *node = it.elem;
		
		Node *fromVar = node_create(parser->allocator, NODE_VAR);
		fromVar->var = storedExpr->let.name;

		if (node->isRest) {
			node->target->let.expr = node_create(parser->allocator, NODE_REST);
			node->target->let.expr->token = node->target->token;
			node->target->let.expr->rest = (NodeRest){
				.from = fromVar,
				.kind = NODEREST_FIX_INDEX,
				.fixIndexs = {
					.before = before,
					.after = after,
				}
			};
		}

		else {
			node->target->let.expr = node_create(parser->allocator, NODE_ACCESS);
			node->target->let.expr->token = node->target->token;
			node->target->let.expr->access = (NodeAccess){
				.kind = NODEACCESS_FIX_INDEX,
				.from = fromVar,
				.fixIndex = {
					.index = node->afterVariadic ? totalSlots - 1 - node->idx : node->idx,
					.fromEnd = node->afterVariadic,
				}, 
			};
		}

		dynlist_pushBack(&block->block.nodes, &node->target);
	}

	storedExpr->let.pattern = (typeof(storedExpr->let.pattern)){
		.kind = NODELET_PATTERN_TUPLE,
		.tuple = {
			.isVariadic = seenVariadic,
			.before = before,
			.after = after,
		}
	};

end:;
	if (!ret) {
		dynlist_forEach(letNodes, it)
			node_destroy(it.elem->target);
	}
	dynlist_destroy(letNodes);
	return ret;
}

static bool handleLet(Parser *parser, const Lexer *lexer, Node *block, const char *filePath) {
	const Token *tok = consume(parser, lexer);

	bool isMutable = false;
	switch (tok->kind) {
		case (TOKEN_MUT):
			isMutable = true;
			tok = expect(parser, lexer, TOKEN_IDENT, filePath);
			if (!tok)
				return false;

		case (TOKEN_IDENT):
			Node *varNode = node_create(parser->allocator, NODE_LET);

			varNode->token = tok;
			varNode->let.isMutable = isMutable;
			varNode->let.name = tok->ident;
			if (peek(parser, lexer) == TOKEN_COLON) {
				skip(parser);
				varNode->let.type = handleType(parser, lexer, filePath);
				if (!varNode->let.type) {
					node_destroy(varNode);
					return false;
				}
			}
			else
				varNode->let.type = nodeTypeAuto(parser);
			
			if (peek(parser, lexer) == TOKEN_ASSIGN) {
				skip(parser);
				varNode->let.expr = handleExpression(parser, lexer, filePath);
				if (!varNode->let.expr) {
					node_destroy(varNode);
					return false;
				}
			}
			dynlist_pushBack(&block->block.nodes, &varNode);
			return true;

		case (TOKEN_LCBRACKET):
			return handleLetStructMembers(parser, lexer, block, filePath);

		case (TOKEN_LPAREN):
			return handleLetTuple(parser, lexer, block, filePath);

		default:
			parserError(tok, filePath, "unexpected token");
			return false;
	}
}

static Node *handleBlock(Parser *parser, const Lexer *lexer, const char *filePath);

static Node *handleCond(Parser *parser, const Lexer *lexer, const char *filePath) {
	Node *node = node_create(parser->allocator, NODE_COND);

	node->cond.cond = handleExpression(parser, lexer, filePath);
	if (!node->cond.cond) {
		node_destroy(node);
		return nullptr;
	}

	if (!expect(parser, lexer, TOKEN_LCBRACKET, filePath)) {
		node_destroy(node);
		return nullptr;
	}

	node->cond.then = handleBlock(parser, lexer, filePath);
	if (!node->cond.then) {
		node_destroy(node);
		return nullptr;
	}

	skipNewlines(parser, lexer);

	if (peek(parser, lexer) == TOKEN_ELSE) {
		skip(parser);
		
		Node *then = nullptr;
		const Token *tok = consume(parser, lexer);
		switch (tok->kind) {
			case (TOKEN_IF):
				then = handleCond(parser, lexer, filePath);
				break ;

			case (TOKEN_LCBRACKET):
				then = handleBlock(parser, lexer, filePath);
				break ;

			default:
				parserError(tok, filePath, "expected block or if statement");
				node_destroy(node);
				return nullptr;
		}
		if (!then)
			return nullptr;
		node->cond.or = then;
	}

	return node;
}

static Node *handleLoop(Parser *parser, const Lexer *lexer, const char *filePath) {
	Node *node = node_create(parser->allocator, NODE_LOOP);

	if (peek(parser, lexer) != TOKEN_LCBRACKET) {
		node->loop.cond = handleExpression(parser, lexer, filePath);
		if (!node->loop.cond) {
			node_destroy(node);
			return nullptr;
		}

		if (!expect(parser, lexer, TOKEN_LCBRACKET, filePath)) {
			node_destroy(node);
			return nullptr;
		}
	}
	else 
		skip(parser);
	
	node->loop.block = handleBlock(parser, lexer, filePath);
	if (!node->loop.block) {
		node_destroy(node);
		return nullptr;
	}

	return node;
}

static Node *handleReturn(Parser *parser, const Lexer *lexer, const char *filePath) {
	Node *node = node_create(parser->allocator, NODE_RETURN);

	if (!isTokenEndOfStatement(peek(parser, lexer))) {
		node->ret.value = handleExpression(parser, lexer, filePath);
		if (!node->ret.value) {
			node_destroy(node);
			return nullptr;
		}
	}

	return node;
}

static Node *handleTypename(Parser *parser, const Lexer *lexer, const char *filePath) {
	Node *node = node_create(parser->allocator, NODE_TYPENAME);

	const Token *tok = expect(parser, lexer, TOKEN_IDENT, filePath);
	if (!tok) {
		node_destroy(node);
		return nullptr;
	}

	node->typename.name = tok->ident;

	if (!expect(parser, lexer, TOKEN_COLON, filePath)) {
		node_destroy(node);
		return nullptr;
	}

	node->typename.definition = handleType(parser, lexer, filePath);
	if (!node->typename.definition) {
		node_destroy(node);
		return nullptr;
	}

	return node;
}

static Node *handleBlock(Parser *parser, const Lexer *lexer, const char *filePath) {
	Node *node = node_create(parser->allocator, NODE_BLOCK);

	while (true) {
		Node *innerNode = nullptr;
		
		const Token *tok = consume(parser, lexer);
		switch (tok->kind) {
			case (TOKEN_RCBRACKET):
				return node;

			case (TOKEN_EOF):
				parserError(consume(parser, lexer), filePath, 
					"abrupt eof when parsing block");
				break ;

			case (TOKEN_NEWLINE):
				continue ;

			case (TOKEN_TYPENAME):
				innerNode = handleType(parser, lexer, filePath);
				break ;

			case (TOKEN_LET):
				if (!handleLet(parser, lexer, node, filePath))
					break ;
				continue ;

			case (TOKEN_RETURN):
				innerNode = handleReturn(parser, lexer, filePath);
				break ;

			case (TOKEN_IF):
				innerNode = handleCond(parser, lexer, filePath);
				break ;

			case (TOKEN_LOOP):
				innerNode = handleLoop(parser, lexer, filePath);
				break ;

			case (TOKEN_BREAK):
				innerNode = node_create(parser->allocator, NODE_BREAK);
				break ;

			case (TOKEN_CONTINUE):
				innerNode = node_create(parser->allocator, NODE_CONTINUE);
				break ;

			default:
				parser->idx--;
				innerNode = handleExpression(parser, lexer, filePath);
				break ;
		}

		if (!innerNode) {
			node_destroy(node);
			return nullptr;
		}
		
		if (tok)
			innerNode->token = tok;
		dynlist_pushBack(&node->block.nodes, &innerNode);
	}
}

static Node *handleFnArg(Parser *parser, const Lexer *lexer, const char *filePath) {
	Node *node = node_create(parser->allocator, NODE_ARG);

	if (peek(parser, lexer) == TOKEN_MUT) {
		skip(parser);
		node->isMutable = true;
	}

	const Token *tok = expect(parser, lexer, TOKEN_IDENT, filePath);
	if (!tok) {
		node_destroy(node);
		return nullptr;
	}

	node->arg.name = tok->ident;

	if (!expect(parser, lexer, TOKEN_COLON, filePath)) {
		node_destroy(node);
		return nullptr;
	}

	node->arg.type = handleType(parser, lexer, filePath);
	if (!node->arg.type) {
		node_destroy(node);
		return nullptr;
	}

	node->token = tok;
	return node;
}

static Node *handleFn(Parser *parser, const Lexer *lexer, const char *filePath) {
	Node *node = node_create(parser->allocator, NODE_FN);

	if (peek(parser, lexer) == TOKEN_EXTERN) {
		skip(parser);
		node->fn.isExtern = true;
	}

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

	if (peek(parser, lexer) != TOKEN_RPAREN) {
		do {
			Node *arg = handleFnArg(parser, lexer, filePath);
			if (!arg) {
				node_destroy(node);
				return nullptr;
			}
			dynlist_pushBack(&node->fn.args, &arg);
		} while (peek(parser, lexer) == TOKEN_COMMA && skip(parser));
		if (!expect(parser, lexer, TOKEN_RPAREN, filePath)) {
			node_destroy(node);
			return nullptr;
		}
	}
	else
		skip(parser);

	if (peek(parser, lexer) == TOKEN_COLON) {
		skip(parser);
		
		bool isMut = false;
		if (peek(parser, lexer) == TOKEN_MUT) {
			skip(parser);
			isMut = true;
		}

		node->fn.returnType = handleType(parser, lexer, filePath);
		if (!node->fn.returnType) {
			node_destroy(node);
			return nullptr;
		}
		node->fn.returnType->isMutable = isMut;
	}
	else {
		if (node->fn.isExtern) {
			parserError(tok, filePath, "extern function return type must be defined");
			node_destroy(node);
			return nullptr;
		}	
		node->fn.returnType = nodeTypeAuto(parser);
	}

	if (peek(parser, lexer) == TOKEN_LCBRACKET) {
		if (node->fn.isExtern) {
			parserError(tok, filePath, "extern function can only be declared");
			node_destroy(node);
			return nullptr;
		}
		
		skip(parser);
		node->fn.block = handleBlock(parser, lexer, filePath);
		if (!node->fn.block) {
			node_destroy(node);
			return nullptr;
		}
	}

	return node;
}

Parser *parser_create(Allocator *allocator) {
	Dynlist(Node *) nodes;
	dynlist_init(allocator, &nodes);

	Dynlist(String) tmpVars;
	dynlist_init(allocator, &tmpVars);

	Parser *parser = allocator_alloc(allocator, sizeof(Parser));
	*parser = (Parser){
		.allocator = allocator,
		.nodes = nodes,
		.tmpVars = tmpVars,
	};

	return parser;
}

bool parser_parse(Parser *parser, const Lexer *lexer, const char *filePath) {
	dynlist_forEach(parser->nodes, it)
		node_destroy(*it.elem);
	dynlist_clear(parser->nodes);
	parser->idx = 0;

	while (true) {
		const Token *tok = consume(parser, lexer);
		
		Node *node = nullptr;
		switch (tok->kind) {
			case (TOKEN_FN):
				node = handleFn(parser, lexer, filePath);
				break ;

			case (TOKEN_TYPENAME):
				node = handleTypename(parser, lexer, filePath);
				break ;

			case (TOKEN_NEWLINE):
				continue ;

			case (TOKEN_EOF):
				return true;

			default:
				parserError(tok, filePath, "expected fonction declaration");
				break ;
		}

		if (!node)
			return false;
		node->token = tok;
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
	dynlist_forEach(parser->tmpVars, it)
		string_destroy(*it.elem);
	dynlist_destroy(parser->tmpVars);
	dynlist_forEach(parser->nodes, it)
		node_destroy(*it.elem);
	dynlist_destroy(parser->nodes);
	allocator_free(parser->allocator, parser);
}
