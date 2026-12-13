#include "compiler/resolver.h"
#include "shic/debug/assert.h"
#include <ctype.h>

typedef struct resolverScope {
	struct resolverScope *parent;
	Map *values;
} ResolverScope;

static ResolverScope *scopeCreate(Resolver *resolver, ResolverScope *parent) {
	Map *values = map_create(allocator(resolver->arena),
		sizeof(StringView), sizeof(Type *),
		map_stringviewHash, map_stringviewCmp);

	ResolverScope *scope = arena_alloc(resolver->arena, sizeof(ResolverScope));
	*scope = (ResolverScope){
		.parent = parent,
		.values = values,
	};

	return scope;
}

static void scopeAdd(ResolverScope *scope, StringView name, Type *type) {
	map_insert(scope->values, &name, &type);
}

static Type *_scopeGetIntern(ResolverScope *scope, const Node *node) {
	Type *type = nullptr;

	switch (node->kind) {
		case (NODE_VAR):
			Type **storedType = map_get(scope->values, &node->var);
			if (storedType)
				type = *storedType;
			break ;

		default:
			unreachable();
	}

	return type ? type : scope->parent ? _scopeGetIntern(scope->parent, node) : nullptr;
}

static Type *scopeGet(ResolverScope *scope, const Node *node, const char *filePath) {
	Type *type = _scopeGetIntern(scope, node);

	if (type)
		return type;
	switch (node->kind) {
		case (NODE_VAR):
			error("[{}] undefined variable", filePath);
			break ;

		default:
			unreachable();
	}
	return nullptr;
}

static Type *typeFromNode(Resolver *resolver, Node *node, const char *filePath) {
	Type *type = nullptr;
	
	switch (node->kind) {
		case (NODE_TYPE):
			Type **cachedTypePtr = map_get(resolver->types, &node->type.name);
			
			if (!cachedTypePtr) {
				error("[{}] undefined type", filePath);
				return nullptr;
			}
			type = cachedTypePtr ? *cachedTypePtr : nullptr;
			break ;

		default:
			unreachable();
	}

	node->solvedType = type;
	return type;
}

static void typesInit(Resolver *resolver) {
	const struct {
		StringView name;
		TypeKind kind;
		TypeDesc desc;
	} BUILTINS[] = {
#define X(cstr, target) { .name = STRINGVIEW(cstr), .kind = TYPE_PRIMITIVE, .desc = { .primitive = target } },
		_TYPE_PRIMITIVE_LIST(X)
#undef X
		{ .name = STRINGVIEW("none"), .kind = TYPE_VOID }
	};
	
	map_clear(resolver->types);
	for (u64 i = 0; i < ARRAY_SIZE(BUILTINS); i++) {
		Type *type = 
			type_create(allocator(resolver->arena), BUILTINS[i].kind);
		type->desc = BUILTINS[i].desc;
		map_insert(resolver->types, &BUILTINS[i].name, &type);
	}
}

static bool addCastIfNeeded(Resolver *resolver, Node **node, Type *src, Type *target, const char *filePath) {
	Node *expr = *node;

	if (type_eq(src, target))
		return true;

	if (!type_castable(src, target)) {
		error("[{}] canno't cast type", filePath);
		return false;
	}

	if (expr->kind != NODE_VALUE) {
		Node *cast = node_create(resolver->allocator, NODE_CAST);

		cast->cast.expr = expr;
		cast->solvedType = target;
		*node = cast;
	}
	else {
		expr->value = any_numberCast(expr->value, target->desc.primitive);
		expr->solvedType = target;
		assert(expr->value.kind != ANY_UNKNOWN, "panic");
	}
	return true;
}

static Type *resolveExpression(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath);

static Type *_resolveExpressionIntern(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath) {
	switch (node->kind) {
		case (NODE_CALL):
			Type *callerType = resolveExpression(resolver, node->call.caller, scope, filePath);
			if (!callerType)
				return nullptr;

			if (callerType->kind != TYPE_FUNCTION) {
				error("[{}] value isn't a function type", filePath);
				return nullptr;
			}
			if (dynlist_size(callerType->desc.fn.argTypes) != dynlist_size(node->call.args)) {
				error("[{}] arguments count does not match", filePath);
				return nullptr;
			}

			dynlist_forEach(callerType->desc.fn.argTypes, it) {
				Type *argExpectedType = *it.elem; 
				Node **argNodePtr = &node->call.args[it.idx];
				Type *argType = resolveExpression(resolver, *argNodePtr, scope, filePath);
				if (!argType)
					return nullptr;

				if (!addCastIfNeeded(resolver, argNodePtr, argType, argExpectedType, filePath))
					return nullptr;
			}

			return callerType->desc.fn.retType;

		case (NODE_BINARY):
			Type *lbvalType = resolveExpression(resolver, node->binary.left, scope, filePath);
			if (!lbvalType)
				return nullptr;

			Type *rbvalType = resolveExpression(resolver, node->binary.right, scope, filePath);
			if (!rbvalType)
				return nullptr;

			Type *binaryTypeRet;
			switch (node->binary.op) {
				case (TOKEN_ADD):
				case (TOKEN_SUB):
				case (TOKEN_STAR):
				case (TOKEN_SLASH):
					binaryTypeRet = type_common(lbvalType, rbvalType);
					if (!binaryTypeRet)
						return nullptr;
					if (!addCastIfNeeded(resolver, &node->binary.left, lbvalType, binaryTypeRet, filePath))
						return nullptr;
					if (!addCastIfNeeded(resolver, &node->binary.right, rbvalType, binaryTypeRet, filePath))
						return nullptr;
					break ;

				case (TOKEN_ASSIGN):
					binaryTypeRet = lbvalType;
					if (!addCastIfNeeded(resolver, &node->binary.right, rbvalType, binaryTypeRet, filePath))
						return nullptr;
					break ;

				default:
					unreachable();
			}
			return binaryTypeRet;

		case (NODE_LUNARY):
		case (NODE_RUNARY):
			Type *unaryType = resolveExpression(resolver, node->unary.expr, scope, filePath);
			if (!unaryType)
				return nullptr;

			Type *unaryTypeRet = unaryType;
			switch (node->unary.op) {
				default:
					unreachable();
			}
			return unaryTypeRet;

		case (NODE_CAST):
			Type *castType = typeFromNode(resolver, node->cast.type, filePath);
			if (!castType)
				return nullptr;

			if (!resolveExpression(resolver, node->cast.expr, scope, filePath))
				return nullptr;

			return castType;

		case (NODE_VAR):
			return scopeGet(scope, node, filePath);

		case (NODE_VALUE):
			StringView valueTypeSv = 
				any_kindSV(node->value);
			
			string_clear(resolver->tmpStringBuf);
			string_appendCstr(&resolver->tmpStringBuf, valueTypeSv.str, valueTypeSv.len);
			for (u64 i = 0; resolver->tmpStringBuf[i]; i++)
				resolver->tmpStringBuf[i] = tolower(resolver->tmpStringBuf[i]);

			valueTypeSv = stringview(resolver->tmpStringBuf);
			return *(Type **)map_get(resolver->types, &valueTypeSv);

		default:
			unreachable();
	}
}

static Type *resolveExpression(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath) {
	Type *type = _resolveExpressionIntern(resolver, node, scope, filePath);

	node->solvedType = type;
	return type;
}

static bool resolveStatement(Resolver *resolver, Node *node, ResolverScope *scope, Type *expectedReturnType, const char *filePath) {
	switch (node->kind) {
		case (NODE_FN):
			Type *fnType = type_create(allocator(resolver->arena), TYPE_FUNCTION);
			Type *fnRetType = typeFromNode(resolver, node->fn.returnType, filePath);
			if (!fnRetType)
				return false;

			fnType->desc.fn.retType = fnRetType;
			
			ResolverScope *argScope = scopeCreate(resolver, scope);
			dynlist_forEach(node->fn.args, it) {
				Node *current = *it.elem;
				Type *argType = typeFromNode(resolver, current->arg.type, filePath);
				if (!argType)
					return false;
				if (argType->kind == TYPE_VOID) {
					error("[{}] argument type can't be none", filePath);
					return false;
				}

				dynlist_pushBack(&fnType->desc.fn.argTypes, &argType);
				scopeAdd(argScope, current->arg.name, argType);
			}

			scopeAdd(scope, node->fn.name, fnType);
			if (node->fn.block) {
				if (!resolveStatement(resolver, node->fn.block, argScope, fnRetType, filePath))
					return false;
			}
			node->solvedType = fnType;
			break ;

		case (NODE_BLOCK):
			ResolverScope *blockScope = scopeCreate(resolver, scope);

			dynlist_forEach(node->block.nodes, it) {
				Node *current = *it.elem;

				if (!resolveStatement(resolver, current, blockScope, expectedReturnType, filePath))
					return false;
			}
			break ;

		case (NODE_LET):
			Type *letType = typeFromNode(resolver, node->let.type, filePath);
			if (!letType)
				return false;

			if (node->let.expr) {
				Type *letExprType = resolveExpression(resolver, node->let.expr, scope, filePath);
				if (!letExprType)
					return false;

				if (!addCastIfNeeded(resolver, &node->let.expr, letExprType, letType, filePath))
					return false;
			}
			scopeAdd(scope, node->let.declName, letType);
			node->solvedType = letType;
			break ;

		case (NODE_RETURN):
			if (!node->ret.value) {
				if (expectedReturnType->kind == TYPE_VOID)
					break ;
				error("[{}] expected value on return statement", filePath);
				return false;
			}
		
			Type *retExprType = resolveExpression(resolver, node->ret.value, scope, filePath);
			if (!retExprType)
				return false;

			if (!addCastIfNeeded(resolver, &node->ret.value, retExprType, expectedReturnType, filePath))
				return false;
			break ;

		default:
			if (!resolveExpression(resolver, node, scope, filePath))
				return false;
			break ;
	}

	return true;
}

Resolver *resolver_create(Allocator *allocator) {
	Arena *arena = arena_create(allocator, 1024);

	Map *types = 
		map_create(allocator,
			sizeof(StringView), sizeof(Type *),
			map_stringviewHash, map_stringviewCmp);

	String tmpStringBuf;
	string_init(allocator, &tmpStringBuf, nullptr, 64);
	
	Resolver *resolver = allocator_alloc(allocator, sizeof(Resolver));
	*resolver = (Resolver){
		.allocator = allocator,
		.arena = arena,
		.types = types,
		.tmpStringBuf = tmpStringBuf
	};

	return resolver;
}

bool resolver_resolve(Resolver *resolver, Parser *parser, const char *filePath) {
	arena_clear(resolver->arena);
	typesInit(resolver);

	ResolverScope *mainScope = scopeCreate(resolver, nullptr);
	bool ret = true;

	dynlist_forEach(parser->nodes, it) {
		Node *current = *it.elem;

		if (!resolveStatement(resolver, current, mainScope, nullptr, filePath)) {
			ret = false;
			break ;
		}
	}

	return ret;
}

void resolver_destroy(Resolver *resolver) {
	if (!resolver)
		return ;
	string_destroy(resolver->tmpStringBuf);
	map_destroy(resolver->types);
	arena_destroy(resolver->arena);
	allocator_free(resolver->allocator, resolver);
}
