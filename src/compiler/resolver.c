#include "compiler/resolver.h"
#include "shic/debug/assert.h"
#include "shic/error/error.h"
#include "shic/io/print.h"

typedef enum : u8 {
	BUILTINFN_FN,
	BUILTINFN_TYPE,
	BUILTINFN_METHOD,
} BuiltinFunctionKind;

#define _BUILTINS_FUNCTION_LIST(X) \
	X("slice", 2, BUILTINFN_FN, Slice) \
	X("typeof", 1, BUILTINFN_TYPE, Typeof) \
	X("sizeof", 1, BUILTINFN_FN, Sizeof)
#define _BUILTINS_METHOD_LIST(X) \
	X("size", 0, TYPE_ARRAY, Size)

typedef struct {
	enum {
		RS_VAR,
		RS_CONSTANT,
		RS_TYPE,
		RS_FN
	} kind;
	Type *type;
	union {
		struct { bool mutable; } var;
		struct { Node *value; } constant;
		struct { Map *set; } fn;
	};
} ResolverScopeValue;

typedef struct resolverScope {
	struct resolverScope *parent;
	Map *values;
} ResolverScope;

typedef Type *(*BuiltinFunctionCallback)(Resolver *, Node *, ResolverScope *, Type *, const char *);

typedef struct {
	StringView name;
	u64 argCount;
	BuiltinFunctionKind kind;
	union {
		struct { TypeKind fromTarget; } method;
	};
} BuiltinFunction;

const StringView MAIN_SV = STRINGVIEW("main");
const StringView MAIN_CHANGEDNAME = STRINGVIEW("__olic_main");

const CompileOptions *compileOptions = nullptr;

static Hash builtinfunctionHash(Map *, const void *ptr) {
	const BuiltinFunction *fn = ptr;

	Hash hash = 
		hash_add_sv(0xdeadbeef, fn->name);
	hash = hash_add_u64(hash, fn->argCount);
	hash = hash_add_u8(hash, fn->kind);
	switch (fn->kind) {
		case (BUILTINFN_METHOD):
			hash = hash_add_u8(hash, fn->method.fromTarget);
			break ;
		
		default:
			break ;
	}
	return hash;
}

static bool builtinfunctionCmp(Map *, const void *ptr1, const void *ptr2) {
	const BuiltinFunction *fn1 = ptr1;
	const BuiltinFunction *fn2 = ptr2;

	if (fn1->kind != fn2->kind)
		return false;
	switch (fn1->kind) {
		case (BUILTINFN_METHOD):
			if (fn1->method.fromTarget != fn2->method.fromTarget)
				return false;
			break ;

		default:
			break ;
	}
	return fn1->argCount == fn2->argCount && stringview_eq(fn1->name, fn2->name);
}

#define resolverError(nodeptr, fpath, fmt, ...) do { \
		typeof(nodeptr) _nodeptr = (nodeptr); \
		error("[{}:{}] " fmt, \
			fpath, _nodeptr->token->info.line __VA_OPT__(,) __VA_ARGS__); \
		token_infoDump(_nodeptr->token); \
	} while (0)

static ResolverScope *scopeCreate(Resolver *resolver, ResolverScope *parent) {
	Map *values = map_create(allocator(resolver->arena),
		sizeof(StringView), sizeof(ResolverScopeValue),
		map_stringviewHash, map_stringviewCmp);

	ResolverScope *scope = arena_alloc(resolver->arena, sizeof(ResolverScope));
	*scope = (ResolverScope){
		.parent = parent,
		.values = values,
	};

	return scope;
}

static ResolverScopeValue *_scopeGetIntern(ResolverScope *scope, StringView name) {
	if (!scope)
		return nullptr;

	ResolverScopeValue *storedType = 
		map_get(scope->values, &name);
	return storedType ? storedType : _scopeGetIntern(scope->parent, name);
}

static void symbolPropagateMutLValue(Node *node, bool isMut) {
	switch (node->kind) {
		case (NODE_VAR):
			node->isMutable = isMut;
			node->isLValue = true;
			break ;

		case (NODE_ACCESS):
			node->isMutable = isMut;
			node->isLValue = true;
			symbolPropagateMutLValue(node->access.from, isMut);
			break ;

		case (NODE_CALL):
			break ;

		default:
			unreachable();
	}
}

static ResolverScopeValue *scopeGetVar(ResolverScope *scope, StringView name, Node *node, const char *filePath) {
	ResolverScopeValue *type = _scopeGetIntern(scope, name);

	if (type) {
		if (type->kind != RS_VAR) {
			resolverError(node, filePath, "expected variable '{}'", name);
			return nullptr;
		}

		symbolPropagateMutLValue(node, type->var.mutable);
		return type;
	}
	resolverError(node, filePath, "undefined variable '{}'", name);
	return nullptr;
}

static Type *scopeGetType(ResolverScope *scope, StringView name, const Node *node, const char *filePath) {
	ResolverScopeValue *type = _scopeGetIntern(scope, name);

	if (type) {
		if (type->kind != RS_TYPE) {
			resolverError(node, filePath, "expected typename '{}'", name);
			return nullptr;
		}

		return type->type;
	}
	resolverError(node, filePath, "undefined typename '{}'", name);
	return nullptr;
}

static bool scopeAddVar(ResolverScope *scope, Node *node, StringView name, bool isMutable, Type *type, const char *filePath) {
	ResolverScopeValue *rsval = map_get(scope->values, &name);
	if (rsval) {
		resolverError(node, filePath, "redefinition of symbol '{}'", name);
		return false;
	}

	ResolverScopeValue val = {
		.kind = RS_VAR,
		.type = type,
		.var = {
			.mutable = isMutable
		}
	};
	map_insert(scope->values, &name, &val);
	return true;
}

static bool scopeAddConstVar(ResolverScope *scope, Node *node, StringView name, Node *value, Type *type, const char *filePath) {
	ResolverScopeValue *rsval = map_get(scope->values, &name);
	if (rsval) {
		resolverError(node, filePath, "redefinition of symbol '{}'", name);
		return false;
	}

	ResolverScopeValue val = {
		.kind = RS_CONSTANT,
		.type = type,
		.constant = {
			.value = value
		}
	};
	map_insert(scope->values, &name, &val);
	return true;
}

static bool scopeAddType(ResolverScope *scope, Node *node, StringView name, Type *type, const char *filePath) {
	ResolverScopeValue *rsval = map_get(scope->values, &name);
	if (rsval) {
		resolverError(node, filePath, "redefinition of symbol '{}'", name);
		return false;
	}

	ResolverScopeValue val = {
		.kind = RS_TYPE,
		.type = type,
	};
	map_insert(scope->values, &name, &val);
	return true;
}

static StringView mangleFnName(Resolver *resolver, StringView name, Type *type) {
	String str;
	string_init(allocator(resolver->arena), &str, nullptr, 64);

	sprint(&str, "${}", name);
	dynlist_forEach(type->desc.fn.argTypes, it) {
		TypeDescMutable *current = it.elem;
		if (current->isMutable)
			string_append(&str, 'm');
		type_addTypeAsCstrToString(&str, it.elem->type);
	}
	return (StringView){ .str = str, .len = string_length(str) };
}

static bool scopeAddFn(Resolver *resolver, ResolverScope *scope, Node *node, StringView name, Type *type, const char *filePath) {
	ResolverScopeValue *rsval = map_get(scope->values, &name);
	StringView mangledName = mangleFnName(resolver, name, type);

	if (rsval) {
		if (rsval->kind != RS_FN) {
			resolverError(node, filePath, "redefinition of symbol '{}'", name);
			return false;
		}

		if (map_get(rsval->fn.set, &mangledName)) {
			resolverError(node, filePath, "redefinition of function '{}'", name);
			return false;
		}

		node->fn.name = mangledName;
		map_insert(rsval->fn.set, &mangledName, &type);
		return true;
	}

	Map *set = 
		map_create(
			allocator(resolver->arena),
			sizeof(StringView), sizeof(Type *),
			map_stringviewHash, map_stringviewCmp);

	map_insert(set, &mangledName, &type);
	ResolverScopeValue val = {
		.kind = RS_FN,
		.fn = {
			.set = set
		}
	};
	node->fn.name = mangledName;
	map_insert(scope->values, &name, &val);
	return true;
}

static Type *typeFromNode(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath);
static Type *resolveExpression(Resolver *resolver, Node *node, ResolverScope *scope, Type *expectedType, const char *filePath);

static Type *typeFromNodeType(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath) {
	NodeType nodetype = node->type;

	switch (nodetype.kind) {
		case (NODETYPE_VOID):
			return type_create(allocator(resolver->arena), TYPE_VOID);

		case (NODETYPE_AUTO):
			return type_create(allocator(resolver->arena), TYPE_AUTO);

		case (NODETYPE_DIRECT):
			return scopeGetType(scope, node->type.directName, node, filePath);

		case (NODETYPE_FN):
			Type *retType = typeFromNode(resolver, nodetype.fn.retType, scope, filePath);
			if (!retType)
				return nullptr;

			Type *fnType = type_function(allocator(resolver->arena), &(TypeDescMutable){ retType, nodetype.fn.retType->isMutable });
			dynlist_forEach(nodetype.fn.args, it) {
				Node *current = *it.elem;

				Type *argType = typeFromNode(resolver, current, scope, filePath);
				if (!argType)
					return nullptr;
				dynlist_pushBack(&fnType->desc.fn.argTypes, (&(TypeDescMutable){ argType, current->isMutable }));
			}
			return fnType;

		case (NODETYPE_ARRAY):
			Type *elemType = typeFromNode(resolver, nodetype.array.elemType, scope, filePath);
			if (!elemType)
				return nullptr;

			return type_array(allocator(resolver->arena), elemType, false, 0);

		case (NODETYPE_ARRAY_RAW):
			Type *elemTypeRaw = typeFromNode(resolver, nodetype.array.elemType, scope, filePath);
			if (!elemTypeRaw)
				return nullptr;

			return type_arrayRaw(allocator(resolver->arena), elemTypeRaw);

		case (NODETYPE_STRUCT):
			Type *structType = type_struct(allocator(resolver->arena), node->type.strct.isUnion);
			dynlist_forEach(node->type.strct.members, it) {
				Type *valueType = typeFromNode(resolver, it.elem->type, scope, filePath);
				if (!valueType)
					return nullptr;
				if (node->type.strct.isUnion && type_isAuto(valueType)) {
					resolverError(node, filePath, "forbidden auto type in union");
					return nullptr;
				}
				if (!type_structAddMember(structType, valueType, it.elem->name)) {
					resolverError(node, filePath, "member '{}' in struct already exists", it.elem->name);
					return nullptr;
				}
			}
			return structType;

		case (NODETYPE_TUPLE):
			Type *typeTuple = type_create(allocator(resolver->arena), TYPE_TUPLE);
			dynlist_forEach(node->type.tuple.types, it) {
				Type *valueType = typeFromNode(resolver, *it.elem, scope, filePath);
				if (!valueType)
					return nullptr;
				type_tupleAddMember(typeTuple, valueType);
			}
			return typeTuple;

		case (NODETYPE_REF):
			Type *typeRef = 
				type_create(allocator(resolver->arena), TYPE_REF);
			typeRef->desc.ref.type = typeFromNode(resolver, node->type.ref.type, scope, filePath);
			return typeRef;

		case (NODETYPE_ENUM):
			static u64 enumId;

			Type *typeEnum = typeFromNodeType(resolver, node->type.enm.membersType, scope, filePath);
			if (!typeEnum)
				return nullptr;
			if (type_isAuto(typeEnum)) {
				u64 enumSize = dynlist_size(node->type.enm.members);

				typeEnum = resolveExpression(resolver, 
					&node->type.enm.membersType[0], scope, nullptr, filePath);
				for (u64 i = 1; i < enumSize; i++) {
					typeEnum = type_common(typeEnum,
						resolveExpression(resolver, node->type.enm.members[i].value,
							scope, nullptr, filePath));
					
					assert(typeEnum, "panic");
				}
			}

			typeEnum = type_primitive(allocator(resolver->arena), typeEnum->desc.primitive.type);
			typeEnum->desc.primitive.enumId = ++enumId;
			
			dynlist_forEach(node->type.enm.members, it) {
				NodeTypeEnumMember *current = it.elem;

				if (!scopeAddConstVar(scope, node, current->name, current->value, typeEnum, filePath))
					return nullptr;
			}
			return typeEnum;

		default:
			unreachable();
	}
}

static Type *typeFromNode(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath) {
	Type *type = nullptr;
	
	switch (node->kind) {
		case (NODE_TYPE):
			type = typeFromNodeType(resolver, node, scope, filePath);
			break ;

		case (NODE_CALL):
			if (node->call.caller->kind != NODE_VAR) {
				resolverError(node->call.caller, filePath, "expected type-function name");
				return nullptr;
			}

			BuiltinFunction fn = {
				.name = node->call.caller->var,
				.argCount = dynlist_size(node->call.args),
				.kind = BUILTINFN_TYPE,
			};
			
			BuiltinFunctionCallback *cb = map_get(resolver->builtinsFn, &fn);
			if (!cb) {
				resolverError(node->call.caller, filePath, "unknown type-function '{}'", fn.name);
				return nullptr;
			}
			type = (*cb)(resolver, node, scope, nullptr, filePath);
			break ;

		default:
			unreachable();
	}	

	node->solvedType = type;
	return type;
}

static void typesInit(Resolver *resolver, ResolverScope *scope) {
	const struct {
		StringView name;
		TypeKind typeKind;
	} BUILTINS[] = {
		{ .name = STRINGVIEW("none"), .typeKind = TYPE_VOID },
		{ .name = STRINGVIEW("auto"), .typeKind = TYPE_AUTO },
	};

#define X(cstr, target) do { \
		Type *primitiveType = type_primitive(allocator(resolver->arena), target); \
		scopeAddType(scope, nullptr, STRINGVIEW(cstr), primitiveType, nullptr); \
		resolver->primitiveTypes[target] = primitiveType; \
	} while (0);
	_TYPE_PRIMITIVE_LIST(X)
#undef X

	for (u64 i = 0; i < ARRAY_SIZE(BUILTINS); i++) {
		Type *type = type_create(allocator(resolver->arena), BUILTINS[i].typeKind);

		scopeAddType(scope, nullptr, BUILTINS[i].name, type, nullptr);
	}
}

static bool addCastIfNeeded(Resolver *resolver, Node **node, Type *src, Type *target, const char *filePath) {
	Node *expr = *node;

	if (type_eq(src, target))
		return true;

	if (expr->kind == NODE_VALUE && expr->value.kind == NODEVALUE_DIRECT 
			&& target->kind == TYPE_PRIMITIVE) {
		if (target->desc.primitive.enumId) {
			resolverError(*node, filePath, "value not part of enum");
			return false;
		}
		
		Any castedValue = any_numberCast(expr->value.direct, target->desc.primitive.type);
		assert(castedValue.kind != ANY_UNKNOWN, "panic: {}: {}", 
			any_kindSV(expr->value.direct), error_get());

		expr->value.direct = castedValue;
		expr->solvedType = target;
		return true;
	}

	if (expr->kind == NODE_VALUE && expr->value.kind == NODEVALUE_ARRAY 
			&& target->kind == TYPE_ARRAY) {
		Type *targetElem = target->desc.array.elemType;

		dynlist_forEach(expr->value.array.values, it) {
			Node **elem = &expr->value.array.values[it.idx];
			if (!addCastIfNeeded(resolver, elem, (*elem)->solvedType, targetElem, filePath))
				return false;
		}
		expr->solvedType = target;
		return true;
	}

	if (!type_castable(src, target)) {
		resolverError(*node, filePath, "canno't cast type");
		return false;
	}

	Node *cast = node_create(resolver->allocator, NODE_CAST);

	cast->cast.expr = expr;
	cast->solvedType = target;
	*node = cast;
	return true;
}

static Type *resolveBinary(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath) {
	Type *lbvalType = resolveExpression(resolver, node->binary.left, scope, nullptr, filePath);
	if (!lbvalType)
		return nullptr;

	Type *rbvalType = resolveExpression(resolver, node->binary.right, scope, nullptr, filePath);
	if (!rbvalType)
		return nullptr;

	Type *binaryTypeRet = nullptr;
	switch (node->binary.op) {
		case (TOKEN_AND):
		case (TOKEN_OR):
			binaryTypeRet = resolver->primitiveTypes[ANY_BOOL];
			if (!addCastIfNeeded(resolver, &node->binary.left, lbvalType, binaryTypeRet, filePath))
				return nullptr;
			if (!addCastIfNeeded(resolver, &node->binary.right, rbvalType, binaryTypeRet, filePath))
				return nullptr;
			break ;

		case (TOKEN_EQ):
		case (TOKEN_NE):
			if (type_eq(lbvalType, rbvalType) && type_checkIfEq(lbvalType)) {
				binaryTypeRet = resolver->primitiveTypes[ANY_BOOL];
				break ;
			}

		case (TOKEN_GR):
		case (TOKEN_GE):
		case (TOKEN_LR):
		case (TOKEN_LE):
			Type *opType = type_common(lbvalType, rbvalType);
			if (!opType) {
				resolverError(node, filePath, "couldn't find common type for binary operation");
				return nullptr;
			}

			switch (opType->kind) {
				case (TYPE_PRIMITIVE):
				case (TYPE_REF):
					break ;

				default:
					resolverError(node, filePath, "canno't order values");
					return nullptr;
			}

			if (!addCastIfNeeded(resolver, &node->binary.left, lbvalType, opType, filePath))
				return nullptr;
			if (!addCastIfNeeded(resolver, &node->binary.right, rbvalType, opType, filePath))
				return nullptr;
			
			binaryTypeRet = resolver->primitiveTypes[ANY_BOOL];
			break ;

		case (TOKEN_MODULO):
		case (TOKEN_BAND):
		case (TOKEN_BOR):
			binaryTypeRet = type_common(lbvalType, rbvalType);
			if (!binaryTypeRet) {
				resolverError(node, filePath, "no common type for binary operation");
				return nullptr;
			}

			if (!type_isInteger(binaryTypeRet)) {
				resolverError(node, filePath, "operation require integers");
				return nullptr;
			}

			if (!addCastIfNeeded(resolver, &node->binary.left, lbvalType, binaryTypeRet, filePath))
				return nullptr;
			if (!addCastIfNeeded(resolver, &node->binary.right, rbvalType, binaryTypeRet, filePath))
				return nullptr;
			break ;

		case (TOKEN_ADD):
		case (TOKEN_SUB):
		case (TOKEN_STAR):
		case (TOKEN_SLASH):
			binaryTypeRet = type_common(lbvalType, rbvalType);
			if (!binaryTypeRet) {
				resolverError(node, filePath, "no common type for binary operation");
				return nullptr;
			}

			if (!addCastIfNeeded(resolver, &node->binary.left, lbvalType, binaryTypeRet, filePath))
				return nullptr;
			if (!addCastIfNeeded(resolver, &node->binary.right, rbvalType, binaryTypeRet, filePath))
				return nullptr;
			break ;

		case (TOKEN_ASSIGN):
			if (!node->binary.left->isLValue) {
				resolverError(node->binary.left, filePath, "value is not assignable");
				return nullptr;
			}

			if (!node->binary.left->isMutable) {
				resolverError(node->binary.left, filePath, "value is immutable");
				return nullptr;
			}


			binaryTypeRet = lbvalType;
			if (!addCastIfNeeded(resolver, &node->binary.right, rbvalType, binaryTypeRet, filePath))
				return nullptr;
			break ;

		default:
			unreachable();
	}
	return binaryTypeRet;
}

static Type *resolveUnary(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath) {
	Type *unaryType = resolveExpression(resolver, node->unary.expr, scope, nullptr, filePath);
	if (!unaryType)
		return nullptr;

	Type *unaryTypeRet = unaryType;
	switch (node->unary.op) {
		case (TOKEN_INC):
		case (TOKEN_DEC):
			if (!node->unary.expr->isLValue) {
				resolverError(node->unary.expr, filePath, "value is not assignable");
				return nullptr;
			}

			if (!node->unary.expr->isMutable) {
				resolverError(node->unary.expr, filePath, "valus is immutable");
				return nullptr;
			}
			break ;

		default:
			unreachable();
	}
	return unaryTypeRet;
}

static Type *resolveValue(Resolver *resolver, Node *node, ResolverScope *scope, Type *expectedType, const char *filePath) {
	switch (node->value.kind) {
		case (NODEVALUE_DIRECT):	
			Any direct = node->value.direct;

			switch (direct.kind) {
				case (ANY_SV):
					return type_array(allocator(resolver->arena), resolver->primitiveTypes[ANY_CHAR], true, direct.sv.len);

				default:
					return resolver->primitiveTypes[direct.kind];
			}

		case (NODEVALUE_ARRAY):
			Type *elemExpected = 
				expectedType && expectedType->kind == TYPE_ARRAY
				? expectedType->desc.array.elemType : nullptr;

			Dynlist(Node *) values = node->value.array.values;
			u64 count = dynlist_size(values);

			if (!count) {
				if (elemExpected)
					return expectedType;
				resolverError(node, filePath, "canno't infer the type of an empty array");
				return nullptr;
			}

			Type *common = elemExpected;
			for (u64 i = 0; i < count; i++) {
				Type *elemType = resolveExpression(resolver, values[i], scope, elemExpected, filePath);
				if (!elemType)
					return nullptr;

				if (!elemExpected) {
					common = common ? type_common(common, elemType) : elemType;
					if (!common) {
						resolverError(node, filePath, "no common type for array elements");
						return nullptr;
					}
				}
			}

			for (u64 i = 0; i < count; i++) {
				if (!addCastIfNeeded(resolver, &values[i], values[i]->solvedType, common, filePath))
					return nullptr;
			}

			return type_array(allocator(resolver->arena), elemExpected ? elemExpected : common, true, count);

		case (NODEVALUE_STRUCT):
			if (!expectedType || expectedType->kind != TYPE_STRUCT) {
				resolverError(node, filePath, "structure can't be infered");
				return nullptr;
			}

			auto st = node->value.strct;
			u64 valuesCount = dynlist_size(st.values);
			u64 expectedMemCount = dynlist_size(expectedType->desc.strct.members);
			
			if (expectedType->desc.strct.isUnion) {
				if (valuesCount != 1) {
					resolverError(node, filePath, "union initialization must only init one value");
					return nullptr;
				}
			}

			else if (st.hasSpread ? expectedMemCount < valuesCount : expectedMemCount != valuesCount) {
				resolverError(node, filePath, "structure value size mismatch");
				return nullptr;
			}

			Map *tmpMap = 
				map_create(
					allocator(resolver->arena), 
					sizeof(StringView), 0,
					map_stringviewHash, map_stringviewCmp);

			Node *spreadNode = nullptr;
			Type *spreadType = nullptr;
			u64 spreadNodeIndex = 0;
			dynlist_forEach(node->value.strct.values, it) {
				NodeValueStructValue *value = it.elem;

				if (value->isSpread) {					
					spreadNode = value->value;
					spreadType = resolveExpression(resolver, spreadNode, scope, expectedType, filePath);
					spreadNodeIndex = it.idx;
					if (!spreadType)
						return nullptr;
					if (spreadType->kind != TYPE_STRUCT) {
						resolverError(spreadNode, filePath, "spreading non accessable type");
						return nullptr;
					}
					if (spreadType->desc.strct.isUnion) {
						resolverError(spreadNode, filePath, "spreading on union");
						return nullptr;
					}
					continue ;
				}

				if (value->memberName.len) {
					if (map_has(tmpMap, &value->memberName)) {
						resolverError(value->value, filePath, "redefinition of struct member '{}'", value->memberName);
						return nullptr;
					}

					value->memberIdx = type_structGetMemberIdx(expectedType, value->memberName);
					if (value->memberIdx == TYPE_STRUCTMEMBER_IDX_INVALID) {
						resolverError(value->value, filePath, "no such member in struct");
						return nullptr;
					}

					map_insert(tmpMap, &value->memberName, nullptr);
				}
				else
					value->memberIdx = it.idx;
				
				Type *expectedValueType = expectedType->desc.strct.members[value->memberIdx].type;
				Type *valueType = 
					resolveExpression(
						resolver, value->value, scope,
						type_isAuto(expectedValueType) ? nullptr : expectedValueType, 
						filePath);
				if (!valueType)
					return nullptr;

				if (!type_isAuto(expectedValueType)) {
					if (!addCastIfNeeded(resolver, &value->value, valueType, expectedValueType, filePath))
						return nullptr;
				}
				else
					*expectedValueType = *valueType;
			}

			if (spreadType) {
				if (spreadNode->kind != NODE_VAR) {
					resolverError(spreadNode, filePath, "spread expression must be a variable");
					return nullptr;
				}

				dynlist_forEach(expectedType->desc.strct.members, it) {
					if (map_has(tmpMap, &it.elem->name))
						continue ;

					Type *spreadMemberType = type_structGetMember(spreadType, it.elem->name);
					if (!spreadMemberType) {
						resolverError(spreadNode, filePath, "value doesn't posess missing struct's members '{}'", 
							it.elem->name);
						return nullptr;
					}

					Node *fromVar = node_create(resolver->allocator, NODE_VAR);
					fromVar->token = spreadNode->token;
					fromVar->var = spreadNode->var;
					fromVar->solvedType = spreadType;

					Node *access = node_create(resolver->allocator, NODE_ACCESS);
					access->token = spreadNode->token;
					access->access = (NodeAccess){
						.kind = NODEACCESS_NAME,
						.from = fromVar,
						.name = it.elem->name,
					};
					if (type_isAuto(it.elem->type))
						*it.elem->type = *spreadMemberType;
					access->solvedType = it.elem->type;

					NodeValueStructValue generated = {
						.value = access,
						.memberName = it.elem->name,
						.memberIdx = it.idx,
						.isSpread = false,
					};
					dynlist_pushBack(&node->value.strct.values, &generated);
				}
				dynlist_remove(node->value.strct.values, spreadNodeIndex);
			}
			return expectedType;

		case (NODEVALUE_TUPLE):
			bool isAutoTuple = !expectedType || type_isAuto(expectedType);

			if (!isAutoTuple) {
				if (expectedType->kind != TYPE_TUPLE) {
					resolverError(node, filePath, "unexpected tuple value");
					return nullptr;
				}

				if (dynlist_size(expectedType->desc.tuple.elemTypes) != dynlist_size(node->value.tuple.values)) {
					resolverError(node, filePath, "expected tuple type size differ with given tuple");
					return nullptr;
				}
			}

			Type *tupleType = type_create(allocator(resolver->arena), TYPE_TUPLE);

			dynlist_forEach(node->value.tuple.values, it) {
				Type *expectedElemType = !isAutoTuple 
					? expectedType->desc.tuple.elemTypes[it.idx]
					: nullptr;
				Type *elemType = resolveExpression(
					resolver, *it.elem, scope, 
					expectedElemType ? type_isAuto(expectedElemType) ? nullptr : expectedElemType : nullptr, 
					filePath);
				if (!elemType)
					return nullptr;

				if (expectedElemType) {
					if (!type_isAuto(expectedElemType)) {
						if (!addCastIfNeeded(resolver, it.elem, elemType, expectedElemType, filePath))
							return nullptr;
						elemType = expectedElemType;
					}
					else
						*expectedElemType = *elemType;
				}
				type_tupleAddMember(tupleType, elemType);
			}

			return tupleType;

		default:
			unreachable();
	}
}

static Type *resolveCallBuiltinSize(Resolver *resolver, Node *node, ResolverScope *, Type *fromType, const char *) {
	Node *array = node->call.caller->access.from;

	if (fromType->desc.array.isSized) {
		node->kind = NODE_VALUE;
		node->value = (NodeValue){
			.kind = NODEVALUE_DIRECT,
			.direct = any(fromType->desc.array.size),
		};
	}

	else {
		node->kind = NODE_BUILTIN;
		node->callBuiltin = (NodeBuiltin){
			.kind = BUILTIN_ARRAY_SIZE,
			.array = array
		};
	}
	return resolver->primitiveTypes[ANY_U64];
}

static Type *resolveCallMethod(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath) {
	Node *caller = node->call.caller;
	u64 argCount = dynlist_size(node->call.args);
	
	Node *from = caller->access.from;
	Type *fromType = resolveExpression(resolver, from, scope, nullptr, filePath);
	if (!fromType)
		return nullptr;

	StringView accessing = caller->access.name;

	BuiltinFunction fn = {
		.name = accessing,
		.argCount = argCount,
		.kind = BUILTINFN_METHOD,
		.method = {
			.fromTarget = fromType->kind,
		}
	};

	BuiltinFunctionCallback *cb = map_get(resolver->builtinsFn, &fn);
	if (cb)
		return (*cb)(resolver, node, scope, fromType, filePath);

	resolverError(node, filePath, "no such method '{}' associated to value", fn.name);
	return nullptr;
}

static Type *resolveCallBuiltinSlice(Resolver *resolver, Node *node, ResolverScope *scope, Type *expectedType, const char *filePath) {
	Dynlist(Node *) args = node->call.args;

	Type *arg0Type = resolveExpression(resolver, args[0], scope, nullptr, filePath);
	if (!arg0Type)
		return nullptr;
	if (arg0Type->kind != TYPE_ARRAY_RAW && arg0Type->kind != TYPE_ARRAY) {
		resolverError(node, filePath, "slice must take an array or raw array as first argument");
		return nullptr;
	}

	Type *arg1Type = resolveExpression(resolver, args[1], scope, resolver->primitiveTypes[ANY_U64], filePath);
	if (!arg1Type)
		return nullptr;
	if (!addCastIfNeeded(resolver, &args[1], arg1Type, resolver->primitiveTypes[ANY_U64], filePath))
		return nullptr;

	Type *elemType = arg0Type->desc.array.elemType;
	if (expectedType && !type_isAuto(expectedType)) {
		if (expectedType->kind != TYPE_ARRAY) {
			resolverError(node, filePath, "slice must output an array");
			return nullptr;
		}

		if (!type_isAnyArray(arg0Type)) {
			if (!type_eq(expectedType->desc.array.elemType, elemType)) {
				resolverError(node, filePath, "slice element type mismatch");
				return nullptr;
			}
		}
		elemType = expectedType->desc.array.elemType;
	}

	node->kind = NODE_BUILTIN;
	node->callBuiltin = (NodeBuiltin){
		.kind = BUILTIN_SLICE,
		.slice = {
			.ptr = args[0],
			.len = args[1]
		}
	};
	return type_array(allocator(resolver->arena), elemType, false, 0);
}

static bool nodeIsType(Resolver *resolver, Node *node, ResolverScope *scope) {
	switch (node->kind) {
		case (NODE_TYPE):
			return true;

		case (NODE_VAR): {
			ResolverScopeValue *sym = 
				_scopeGetIntern(scope, node->var);
			return sym && sym->kind == RS_TYPE;		
		}

		case (NODE_CALL): {
			if (node->call.caller->kind != NODE_VAR)
				break ;

			BuiltinFunction fn = {
				.name = node->call.caller->var,
				.argCount = dynlist_size(node->call.args),
				.kind = BUILTINFN_TYPE
			};
			return map_get(resolver->builtinsFn, &fn);
		}

		case (NODE_VALUE):
			switch (node->value.kind) {
				case (NODEVALUE_TUPLE):
					dynlist_forEach(node->value.tuple.values, it) {
						if (!nodeIsType(resolver, *it.elem, scope))
							return false;
					}
					return true;

				case (NODEVALUE_STRUCT):
					dynlist_forEach(node->value.strct.values, it) {
						if (!nodeIsType(resolver, it.elem->value, scope))
							return false;
					}
					return true;
				
				default:
					return false;
			}

		default:
			return false;
	}

	return false;
}

static Type *typeFromTypeExpr(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath) {
	switch (node->kind) {
		case (NODE_TYPE):
		case (NODE_CALL):
			return typeFromNode(resolver, node, scope, filePath);

		case (NODE_VAR):
			return _scopeGetIntern(scope, node->var)->type;

		case (NODE_VALUE):
			switch (node->value.kind) {
				case (NODEVALUE_TUPLE): {
					Type *tupleT = type_create(allocator(resolver->arena), TYPE_TUPLE);
					
					dynlist_forEach(node->value.tuple.values, it) {
						Type *elemT = typeFromTypeExpr(resolver, *it.elem, scope, filePath);
						if (!elemT)
							return nullptr;
						type_tupleAddMember(tupleT, elemT);
					}
					return tupleT; 
				}

				case (NODEVALUE_STRUCT): {
					Type *structT = type_struct(allocator(resolver->arena), false);

					dynlist_forEach(node->value.strct.values, it) {
						Type *memberT = typeFromTypeExpr(resolver, it.elem->value, scope, filePath);
						if (!memberT)
							return nullptr;

						if (!type_structAddMember(structT, memberT, it.elem->memberName)) {
							resolverError(it.elem->value, filePath, "duplicate struct member: '{}'", it.elem->memberName);
							return nullptr;
						}
					}
					return structT;
				}

				default:
					break ;
			}
			break ;

		default:
			break ;
	}
	return nullptr;
}

static Type *resolveTypeOrExprArg(Resolver *resolver, Node *arg, ResolverScope *scope, const char *filePath) {
	if (nodeIsType(resolver, arg, scope)) {
		Type *t = 
			typeFromTypeExpr(resolver, arg, scope, filePath);
		arg->solvedType = t;
		return t;
	}

	return resolveExpression(resolver, arg, scope, nullptr, filePath);
}

static Type *resolveCallBuiltinTypeof(Resolver *resolver, Node *node, ResolverScope *scope, Type *, const char *filePath) {
	Type *type = resolveTypeOrExprArg(resolver, node->call.args[0], scope, filePath);
	if (!type)
		return nullptr;

	node->kind = NODE_TYPE;
	node->solvedType = type;
	return type;
}

static Type *resolveCallBuiltinSizeof(Resolver *resolver, Node *node, ResolverScope *scope, Type *, const char *filePath) {
	Type *type = resolveTypeOrExprArg(resolver, node->call.args[0], scope, filePath);
	if (!type)
		return nullptr;

	node->kind = NODE_BUILTIN;
	node->callBuiltin = (NodeBuiltin){
		.kind = BUILTIN_SIZEOF,
		.sizeOf = node->call.args[0],
	};
	return type_primitive(resolver->allocator, ANY_U64);
}

static bool resolveCallBuiltin(Resolver *resolver, Node *node, ResolverScope *scope, Type **dest, Type *expectedType, const char *filePath) {
	BuiltinFunction fn = {
		.name = node->call.caller->var,
		.argCount = dynlist_size(node->call.args),
		.kind = BUILTINFN_FN,
	};

	BuiltinFunctionCallback *cb = map_get(resolver->builtinsFn, &fn);
	if (!cb)
		return true;

	*dest = (*cb)(resolver, node, scope, expectedType, filePath);
	return *dest;
}

static Type *resolveAccess(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath) {
	Type *fromType = resolveExpression(resolver, node->access.from, scope, nullptr, filePath);
	if (!fromType)
		return nullptr;

	node->isLValue = node->access.from->isLValue;
	node->isMutable = node->access.from->isMutable;

	switch (node->access.kind) {
		case (NODEACCESS_DYN_INDEX):
			switch (fromType->kind) {
				case (TYPE_ARRAY):
				case (TYPE_ARRAY_RAW):
					break ;

				default:
					resolverError(node, filePath, "accessing non-array value");
					return nullptr;
			}

			Type *indexTypeArray = resolveExpression(resolver, node->access.dynIndex, scope, resolver->primitiveTypes[ANY_U64], filePath);
			if (!indexTypeArray)
				return nullptr;
			if (!addCastIfNeeded(resolver, &node->access.dynIndex, indexTypeArray, resolver->primitiveTypes[ANY_U64], filePath))
				return nullptr;

			return fromType->desc.array.elemType;

		case (NODEACCESS_NAME):
			switch (fromType->kind) {
				case (TYPE_STRUCT):
					Type *memberType = type_structGetMember(fromType, node->access.name);
					if (!memberType) {
						resolverError(node, filePath, "no such member in struct '{}'", node->access.name);
						return nullptr;
					}
					return memberType;

				default:
					resolverError(node, filePath, "accessing non accessable value");
					return nullptr;
			}

		case (NODEACCESS_FIX_INDEX):
			switch (fromType->kind) {
				case (TYPE_TUPLE):
					u64 tupleSize = dynlist_size(fromType->desc.tuple.elemTypes);
					if (node->access.fixIndex.fromEnd) {
						node->access.fixIndex.index = tupleSize - 1 - node->access.fixIndex.index;
						node->access.fixIndex.fromEnd = false;
					}

					if (node->access.fixIndex.index >= tupleSize) {
						resolverError(node, filePath, "tuple index out of range");
						return nullptr;
					}
					return fromType->desc.tuple.elemTypes[node->access.fixIndex.index];

				case (TYPE_ARRAY):
					if (fromType->desc.array.isSized) {
						u64 size = fromType->desc.array.size;

						if (node->access.fixIndex.fromEnd) {
							node->access.fixIndex.index = size - 1 - node->access.fixIndex.index;
							node->access.fixIndex.fromEnd = false;
						}

						if (node->access.fixIndex.index >= size) {
							resolverError(node, filePath, "array index out of range");
							return nullptr;
						}
					}
					return fromType->desc.array.elemType;

				default:
					resolverError(node, filePath, "fixed access on non indexable value");
					return nullptr;
			}

		default:
			unreachable();
	}
}

static Type *resolveRestFixIndexs(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath) {
	Type *fromType = resolveExpression(resolver, node->rest.from, scope, nullptr, filePath);
	if (!fromType)
		return nullptr;
	
	node->isLValue = node->rest.from->isLValue;
	node->isMutable = node->rest.from->isMutable;

	u64 before = node->rest.fixIndexs.before;
	u64 after = node->rest.fixIndexs.after;

	switch (fromType->kind) {
		case (TYPE_TUPLE):
			u64 size = dynlist_size(fromType->desc.tuple.elemTypes);

			if (before + after >= size) {
				resolverError(node, filePath, "tuple size mismatch");
				return nullptr;
			}

			Type *ret = type_create(allocator(resolver->arena), TYPE_TUPLE);
			for (u64 i = before; i + after < size; i++)
				type_tupleAddMember(ret, fromType->desc.tuple.elemTypes[i]);
			return ret;

		case (TYPE_ARRAY):
			if (fromType->desc.array.isSized) {
				u64 size = fromType->desc.array.size;

				if (before + after >= size) {
					resolverError(node, filePath, "array size mismatch");
					return nullptr;
				}
				return type_array(allocator(resolver->arena), fromType->desc.array.elemType, true, size - before - after);
			}
			return type_array(allocator(resolver->arena), fromType->desc.array.elemType, false, 0);

		default:
			resolverError(node, filePath, "rest pattern on non-indexable value");
			return nullptr;
	}
}

static Type *resolveRestDynIndexs(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath) {
	Type *fromType = resolveExpression(resolver, node->rest.from, scope, nullptr, filePath);
	if (!fromType)
		return nullptr;

	node->isLValue = node->rest.from->isLValue;
	node->isMutable = node->rest.from->isMutable;

	Type *typeU64 = resolver->primitiveTypes[ANY_U64];
	
	Node *startNode = node->rest.dynIndex.start;
	Node *endNode = node->rest.dynIndex.end;

	if (startNode) {
		Type *start = resolveExpression(resolver, startNode, scope, typeU64, filePath);
		if (!start)
			return nullptr;
		if (!addCastIfNeeded(resolver, &startNode, start, typeU64, filePath))
			return nullptr;
	}
		
	if (endNode) {
		Type *end = resolveExpression(resolver, endNode, scope, typeU64, filePath);
		if (!end)
			return nullptr;
		if (!addCastIfNeeded(resolver, &endNode, end, typeU64, filePath))
			return nullptr;
	}

	switch (fromType->kind) {
		case (TYPE_ARRAY):
			return type_array(allocator(resolver->arena), fromType->desc.array.elemType, false, 0);

		default:
			resolverError(node, filePath, "slicing on unsupported value");
			return nullptr;
	}
}

static Type *resolveRest(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath) {
	switch (node->rest.kind) {
		case (NODEREST_FIX_INDEX):
			return resolveRestFixIndexs(resolver, node, scope, filePath);

		case (NODEREST_DYN_INDEX):
			return resolveRestDynIndexs(resolver, node, scope, filePath);

		default:
			unreachable();
	}
}

static bool patternIsConst(Node *node) {
	switch (node->kind) {
		case (NODE_VALUE):
			switch (node->value.kind) {
				case (NODEVALUE_DIRECT): return true;

				case (NODEVALUE_ARRAY):
					dynlist_forEach(node->value.array.values, it) {
						if (!patternIsConst(*it.elem))
							return false;
					}
					return true;

				case (NODEVALUE_TUPLE):
					dynlist_forEach(node->value.tuple.values, it) {
						if (!patternIsConst(*it.elem))
							return false;
					}
					return true;

				case (NODEVALUE_STRUCT):
					abort("unsupported");
			}

		default:
			return false;
	}
}

static bool resolveMatchPatternValue(Resolver *resolver, Node *value, ResolverScope *scope, Type *expectedType, const char *filePath) {
	switch (expectedType->kind) {
		case (TYPE_ARRAY):
		case (TYPE_TUPLE): {
			if (!patternIsConst(value)) {
				resolverError(value, filePath, "pattern must be constant");
				return false;
			}
		
			Type *patternType = resolveExpression(resolver, value, scope, expectedType, filePath);
			if (!patternType)
				return false;
			if (!type_eq(patternType, expectedType)) {
				resolverError(value, filePath, "pattern type mismatch");
				return false;
			}
			return true;
		}

		case (TYPE_STRUCT):
			abort("match with struct is not supported yet");

		case (TYPE_PRIMITIVE): {
			bool isEnum = expectedType->desc.primitive.enumId != 0;
			
			Type *patternType = resolveExpression(resolver, value, scope, expectedType, filePath);
			if (!patternType)
				return false;

			if (isEnum) {
				if (!type_eq(patternType, expectedType)) {
					resolverError(value, filePath, "pattern is not a member of this enum");
					return false;
				}
			}

			else {
				if (patternType->kind != TYPE_PRIMITIVE || patternType->desc.primitive.enumId) {
					resolverError(value, filePath, "pattern type mismatch");
					return false;
				}

				if (value->kind == NODE_VALUE && value->value.kind == NODEVALUE_DIRECT) {
					if (!addCastIfNeeded(resolver, &value, patternType, expectedType, filePath))
						return false;
				}
				else {
					resolverError(value, filePath, "pattern must be a constant");
					return false;
				}
			}
			return true;
		}

		default:
			unreachable();
	}
}

static bool resolveMatchPattern(Resolver *resolver, Node *node, NodeMatchPattern *pattern, ResolverScope *scope, Type *expectedType, const char *filePath) {
	switch (pattern->kind) {
		case (NODEMATCH_WILDCARD):
			return true;

		case (NODEMATCH_EXPR):
			return resolveMatchPatternValue(resolver, pattern->expr, scope, expectedType, filePath);

		case (NODEMATCH_RANGE):
			if (expectedType->kind != TYPE_PRIMITIVE
					|| expectedType->desc.primitive.enumId
					|| (!type_isInteger(expectedType) 
						&& !type_isDecimal(expectedType) 
						&& expectedType->desc.primitive.type != ANY_CHAR)) {
				resolverError(node, filePath, "range patterns are only for numerics");
				return false;
			}

			if (pattern->range.start && !resolveMatchPatternValue(resolver, pattern->range.start, scope, expectedType, filePath))
				return false;

			if (pattern->range.end && !resolveMatchPatternValue(resolver, pattern->range.end, scope, expectedType, filePath))
				return false;
		
			return true;

		default:
			unreachable();
	}
}

static Type *resolveMatch(Resolver *resolver, Node *node, ResolverScope *scope, Type *expectedType, const char *filePath) {
	Type *matchValType = resolveExpression(resolver, node->match.matchValue, scope, nullptr, filePath);
	if (!matchValType)
		return nullptr;

	Type *returnedType = nullptr;

	Dynlist(Type *) branchTypes;
	dynlist_init(allocator(resolver->arena), &branchTypes, dynlist_size(node->match.branches));

	dynlist_forEach(node->match.branches, it) {
		NodeMatchBranch *branch = it.elem;

		dynlist_forEach(branch->patterns, it) {
			NodeMatchPattern *pattern = it.elem;

			if (!resolveMatchPattern(resolver, node, pattern, scope, matchValType, filePath))
				return nullptr;
		}

		Type *branchValType = resolveExpression(resolver, branch->value, scope, returnedType, filePath);
		if (!branchValType)
			return nullptr;
		
		if (!expectedType || type_isAuto(expectedType)) {
			returnedType = returnedType ? type_common(returnedType, branchValType) : branchValType;
			if (!returnedType) {
				resolverError(node, filePath, "couldn't infer returned type for match expression");	
				return nullptr;
			}
			dynlist_pushBack(&branchTypes, &branchValType);
		}

		else if (!addCastIfNeeded(resolver, &branch->value, branchValType, expectedType, filePath))
			return nullptr;
	}

	if (!expectedType || type_isAuto(expectedType)) {
		if (expectedType && returnedType->kind == TYPE_VOID) {
			resolverError(node, filePath, "match expression doesn't produce any value");
			return nullptr;
		}

		dynlist_forEach(node->match.branches, it) {
			if (!addCastIfNeeded(resolver, &it.elem->value, branchTypes[it.idx], returnedType, filePath))
				return nullptr;
		}

		if (expectedType)
			*expectedType = *returnedType;
	}

	else
		returnedType = expectedType;

	return returnedType;
}

static Type *_resolveExpressionIntern(Resolver *resolver, Node *node, ResolverScope *scope, Type *expectedType, const char *filePath) {
	switch (node->kind) {
		case (NODE_CALL):
			switch (node->call.caller->kind) {
				case (NODE_ACCESS):
					switch (node->call.caller->access.kind) {
						case (NODEACCESS_NAME):				
							return resolveCallMethod(resolver, node, scope, filePath);

						default:
							break ;	
					}
					break ;

				case (NODE_VAR):
					Type *builtinFnType = nullptr;
					if (!resolveCallBuiltin(resolver, node, scope, &builtinFnType, expectedType, filePath))
						return nullptr;
					if (!builtinFnType)
						break ;
					return builtinFnType;

				default:
					break ;
			}

			Type *callerType = resolveExpression(resolver, node->call.caller, scope, nullptr, filePath);
			if (!callerType)
				return nullptr;

			if (callerType->kind != TYPE_FUNCTION) {
				resolverError(node, filePath, "value isn't of a function type");
				return nullptr;
			}
			if (dynlist_size(callerType->desc.fn.argTypes) != dynlist_size(node->call.args)) {
				resolverError(node, filePath, "function isn't defined");
				return nullptr;
			}

			dynlist_forEach(callerType->desc.fn.argTypes, it) {
				TypeDescMutable *argExpectedType = it.elem; 
				Node **argNodePtr = &node->call.args[it.idx];
				Type *argType = resolveExpression(resolver, *argNodePtr, scope, argExpectedType->type, filePath);
				if (!argType)
					return nullptr;

				if (argExpectedType->type->kind == TYPE_REF) {
					Type *refType = argExpectedType->type->desc.ref.type;

					if (!(*argNodePtr)->isLValue) {
						resolverError(*argNodePtr, filePath, "reference argument must be an lvalue");
						return nullptr;
					}

					if (!type_eq(argType, refType)) {
						resolverError(*argNodePtr, filePath, "reference argument type mismatch");
						return nullptr;
					}

					if (!(*argNodePtr)->isMutable && argExpectedType->isMutable) {
						resolverError(*argNodePtr, filePath, "reference is immutable");
						return nullptr;
					}
				}

				else if (!addCastIfNeeded(resolver, argNodePtr, argType, argExpectedType->type, filePath))
					return nullptr;
			}

			TypeDescMutable *retType = &callerType->desc.fn.retType;
			if (retType->type->kind == TYPE_REF)
				node->isMutable = retType->isMutable;
			return retType->type;

		case (NODE_BINARY):
			return resolveBinary(resolver, node, scope, filePath);

		case (NODE_LUNARY):
		case (NODE_RUNARY):
			return resolveUnary(resolver, node, scope, filePath);

		case (NODE_ACCESS):
			return resolveAccess(resolver, node, scope, filePath);

		case (NODE_CAST):
			Type *castType = typeFromNode(resolver, node->cast.type, scope, filePath);
			if (!castType)
				return nullptr;

			Type *exprType = resolveExpression(resolver, node->cast.expr, scope, castType, filePath);
			if (!exprType)
				return nullptr;
			if (!type_castable(exprType, castType)) {
				resolverError(node, filePath, "can't cast type");
				return nullptr;
			}
			return castType;

		case (NODE_VAR):
			if (!compileOptions->noEntry && stringview_eq(node->var, MAIN_SV))
				node->var = MAIN_CHANGEDNAME;
			
			ResolverScopeValue *sym = scopeGetVar(scope, node->var, node, filePath);
			if (!sym)
				return nullptr;

			if (sym->kind == RS_CONSTANT)
				*node = *sym->constant.value;
			return sym->type;

		case (NODE_VALUE):
			return resolveValue(resolver, node, scope, expectedType, filePath);

		case (NODE_REST):
			return resolveRest(resolver, node, scope, filePath);

		case (NODE_TYPE):
			resolverError(node, filePath, "type can't be used as a value");
			return nullptr;

		case (NODE_MATCH):
			return resolveMatch(resolver, node, scope, expectedType, filePath);

		default:
			unreachable();
	}
}

static Type *resolveExpression(Resolver *resolver, Node *node, ResolverScope *scope, Type *expectedType, const char *filePath) {
	Type *type = _resolveExpressionIntern(resolver, node, scope, expectedType, filePath);

	node->solvedType = type;
	if (!type)
		return nullptr;

	if (type->kind == TYPE_REF) {
		node->isLValue = true;
		return type->desc.ref.type;
	}

	return type;
}

static bool resolveLetPatternTuple(Type *letExprType, Node *node, const char *filePath) {
	switch (letExprType->kind) {
		case (TYPE_ARRAY):
			if (letExprType->desc.array.isSized) {
				u64 arraySize = letExprType->desc.array.size;
				u64 destructurationSize = node->let.pattern.tuple.before + node->let.pattern.tuple.after;
				
				if (node->let.pattern.tuple.isVariadic ? arraySize < destructurationSize : arraySize != destructurationSize) {
					resolverError(node, filePath, "array size mismatch");
					return false;	
				}
			}
			break ;

		case (TYPE_TUPLE):
			u64 tupleExprSize = dynlist_size(letExprType->desc.tuple.elemTypes);
			u64 destructurationSize = node->let.pattern.tuple.before + node->let.pattern.tuple.after;

			if (node->let.pattern.tuple.isVariadic ? tupleExprSize < destructurationSize : tupleExprSize != destructurationSize) {
				resolverError(node, filePath, "tuple size mismatch");
				return false;
			}
			break ;

		default:
			resolverError(node, filePath, "tuple destructuring on non-indexable value");
			return false;
	}
	return true;
}

static bool resolveLet(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath) {
	Type *letType = typeFromNode(resolver, node->let.type, scope, filePath);
	if (!letType)
		return false;

	if (node->let.expr) {
		Type *letExprType = resolveExpression(resolver, node->let.expr, scope, letType, filePath);
		if (!letExprType)
			return false;

		if (node->let.isPattern) {
			switch (node->let.pattern.kind) {
				case (NODELET_PATTERN_TUPLE):
					if (!resolveLetPatternTuple(letExprType, node, filePath))
						return false;
					break ;

				case (NODELET_PATTERN_STRUCT):
					break ;

				default:
					unreachable();
			}
		}

		if (letType->kind == TYPE_REF) {
			if (!node->let.expr->isLValue) {
				resolverError(node->let.expr, filePath, "reference initializer must be an lvalue");
				return false;
			}

			if (!type_isAuto(letType->desc.ref.type)) {
				if (!type_eq(letExprType, letType->desc.ref.type)) {
					resolverError(node->let.expr, filePath, "reference initializer type mistmatch");
					return false;
				}
			}
			else
				*letType->desc.ref.type = *letExprType;

			if (node->let.isMutable && !node->let.expr->isMutable) {
				resolverError(node->let.expr, filePath, "referencing an immutable value");
				return false;
			}
		}

		else if (!type_isAuto(letType)) {
			if (!addCastIfNeeded(resolver, &node->let.expr, letExprType, letType, filePath))
				return false;
		}
		else
			*letType = *letExprType;
	}
	else if (type_isAuto(letType)) {
		resolverError(node, filePath, "canno't infer type for new variable");
		return false;
	}

	if (node->let.isPattern && node->let.expr)
		node->let.isMutable = node->let.expr->isMutable;

	if (!scopeAddVar(scope, node, node->let.name, node->let.isMutable, letType, filePath))
		return false;

	node->solvedType = letType;
	return true;
}

static bool resolveStatement(Resolver *resolver, Node *node, ResolverScope *scope, TypeDescMutable *expectedReturnType, const char *filePath);

static bool resolveFn(Resolver *resolver, Node *node, ResolverScope *scope, const char *filePath) {
	const bool fnIsMain = stringview_eq(node->fn.name, MAIN_SV);
	if (!compileOptions->noEntry && fnIsMain)
		node->fn.name = MAIN_CHANGEDNAME;

	Type *fnRetType = typeFromNode(resolver, node->fn.returnType, scope, filePath);
	if (!fnRetType)
		return false;

	if (fnIsMain) {
		Type *typeI32 = type_primitive(allocator(resolver->arena), ANY_I32);

		if (type_isAuto(fnRetType))
			*fnRetType = *typeI32;
		else if (!type_eq(fnRetType, typeI32)) {
			resolverError(node, filePath, "main return type must be i32");
			return false;
		}
	}
	
	Type *fnType = 
		type_function(allocator(resolver->arena), 
			&(TypeDescMutable){ 
				fnRetType, 
				node->fn.returnType->isMutable 
			});
	
	ResolverScope *argScope = scopeCreate(resolver, scope);
	dynlist_forEach(node->fn.args, it) {
		Node *current = *it.elem;
		Type *argType = typeFromNode(resolver, current->arg.type, scope, filePath);
		if (!argType)
			return false;
		if (argType->kind == TYPE_VOID || type_isAuto(argType)) {
			resolverError(current, filePath, "argument type can't be {}", 
				argType->kind == TYPE_VOID ? "void" : "auto");
			return false;
		}

		current->solvedType = argType;

		bool argIsMut = current->isMutable;
		dynlist_pushBack(&fnType->desc.fn.argTypes, 
			(&(TypeDescMutable){ 
				.type = argType, 
				.isMutable = argIsMut 
			}));
		if (!scopeAddVar(argScope, node, current->arg.name, argIsMut, argType, filePath))
			return false;
	}

	if (!scopeAddFn(resolver, scope, node, node->fn.name, fnType, filePath))
		return false;

	if (node->fn.block) {
		if (!resolveStatement(resolver, node->fn.block, argScope, &fnType->desc.fn.retType, filePath))
			return false;
		if (type_isAuto(fnRetType))
			fnRetType->kind = TYPE_VOID;
	}
	else if (type_isAuto(fnRetType)) {
		if (node->fn.isExtern) {
			resolverError(node, filePath, "extern function's return type must be specified");
			return false;
		}
		resolverError(node, filePath, "canno't infer function return type");
		return false;
	}
	node->solvedType = fnType;
	return true;
}

static bool resolveStatement(Resolver *resolver, Node *node, ResolverScope *scope, TypeDescMutable *expectedReturnType, const char *filePath) {
	switch (node->kind) {
		case (NODE_FN):
			if (!resolveFn(resolver, node, scope, filePath))
				return false;
			break ;

		case (NODE_TYPENAME):
			static u64 typeId;

			Type *type = typeFromNode(resolver, node->typename.definition, scope, filePath);
			if (!type)
				return false;

			u64 *idptr = nullptr;
			switch (type->kind) {
				case (TYPE_STRUCT):
					if (!type->desc.strct.id)
						idptr = &type->desc.strct.id;
				break ;

				default:
					break ;
			}

			if (idptr)
				*idptr = ++typeId;

			if (!scopeAddType(scope, node, node->typename.name, type, filePath))
				return false;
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
			if (!resolveLet(resolver, node, scope, filePath))
				return false;
			break ;

		case (NODE_COND):
			Type *condType = resolveExpression(resolver, node->cond.cond, scope, resolver->primitiveTypes[ANY_BOOL], filePath);
			if (!condType)
				return false;
			if (!addCastIfNeeded(resolver, &node->cond.cond, condType, resolver->primitiveTypes[ANY_BOOL], filePath))
				return false;

			if (!resolveStatement(resolver, node->cond.then, scope, expectedReturnType, filePath))
				return false;

			if (node->cond.or) {
				if (!resolveStatement(resolver, node->cond.or, scope, expectedReturnType, filePath))
					return false;
			}
			break ;

		case (NODE_LOOP):
			if (node->loop.cond) {
				Type *condType = resolveExpression(resolver, node->loop.cond, scope, nullptr, filePath);
				if (!condType)
					return false;
				if (!addCastIfNeeded(resolver, &node->loop.cond, condType, resolver->primitiveTypes[ANY_BOOL], filePath))
					return false;
			}

			resolver->loopDepth++;
			if (!resolveStatement(resolver, node->loop.block, scope, expectedReturnType, filePath))
				return false;
			resolver->loopDepth--;
			break ;

		case (NODE_BREAK):
		case (NODE_CONTINUE):
			if (!resolver->loopDepth) {
				resolverError(node, filePath, "out of loop keyword");
				return false;
			}
			break ;

		case (NODE_RETURN):
			if (!node->ret.value) {
				if (expectedReturnType->type->kind == TYPE_VOID)
					break ;
				resolverError(node, filePath, "expected value on return statement");
				return false;
			}
		
			Type *retExprType = 
				resolveExpression(
					resolver, node->ret.value, scope, 
					type_isAuto(expectedReturnType->type) ? nullptr : expectedReturnType->type, 
					filePath);
			if (!retExprType)
				return false;

			if (!type_isAuto(expectedReturnType->type)) {
				if (expectedReturnType->type->kind == TYPE_REF) {
					if (!node->ret.value->isLValue) {
						resolverError(node->ret.value, filePath, "can't return reference of an rvalue");
						return false;
					}

					if (!node->ret.value->isMutable && expectedReturnType->isMutable) {
						resolverError(node->ret.value, filePath, "expected mutable value");
						return false;
					}

					if (!type_isAuto(expectedReturnType->type->desc.ref.type)) {
						if (!type_eq(retExprType, expectedReturnType->type->desc.ref.type)) {
							resolverError(node->ret.value, filePath, "reference type mismatch");
							return false;
						}
					}
					else
						*expectedReturnType->type->desc.ref.type = *retExprType;
				}

				else if (!addCastIfNeeded(resolver, &node->ret.value, retExprType, expectedReturnType->type, filePath))
					return false;
			}
			else
				*expectedReturnType->type = *retExprType;
			node->solvedType = expectedReturnType->type;
			break ;

		default:
			if (!resolveExpression(resolver, node, scope, nullptr, filePath))
				return false;
			break ;
	}

	return true;
}

Resolver *resolver_create(Allocator *allocator) {
	Arena *arena = arena_create(allocator, 1024);

	Map *builtinsFn = 
		map_create(allocator,
			sizeof(BuiltinFunction), sizeof(BuiltinFunctionCallback),
			builtinfunctionHash, builtinfunctionCmp);

	String tmpStringBuf;
	string_init(allocator, &tmpStringBuf, nullptr, 64);
	
	Resolver *resolver = allocator_alloc(allocator, sizeof(Resolver));
	*resolver = (Resolver){
		.allocator = allocator,
		.arena = arena,
		.builtinsFn = builtinsFn,
		.tmpStringBuf = tmpStringBuf
	};

#define X(sv, argcount, type, cb) map_insert(resolver->builtinsFn, &(BuiltinFunction){ .name = STRINGVIEW(sv), .argCount = argcount, .kind = type }, &(BuiltinFunctionCallback){ CONCAT(resolveCallBuiltin, cb) });
	_BUILTINS_FUNCTION_LIST(X)
#undef X
#define X(sv, argcount, methodT, cb) map_insert(resolver->builtinsFn, &(BuiltinFunction){ .name = STRINGVIEW(sv), .argCount = argcount, .kind = BUILTINFN_METHOD, .method = { .fromTarget = methodT } }, &(BuiltinFunctionCallback){ CONCAT(resolveCallBuiltin, cb) });
	_BUILTINS_METHOD_LIST(X)
#undef X
	return resolver;
}

bool resolver_resolve(Resolver *resolver, Parser *parser, const char *filePath, const CompileOptions *opt) {
	arena_clear(resolver->arena);
	
	ResolverScope *mainScope = 
		scopeCreate(resolver, nullptr);
	typesInit(resolver, mainScope);

	bool ret = true;

	compileOptions = opt;

	Node *realMain = nullptr;
	dynlist_forEach(parser->nodes, it) {
		Node *current = *it.elem;

		if (!resolveStatement(resolver, current, mainScope, nullptr, filePath)) {
			ret = false;
			break ;
		}
	}
	if (realMain)
		dynlist_pushBack(&parser->nodes, &realMain);
	return ret;
}

void resolver_destroy(Resolver *resolver) {
	if (!resolver)
		return ;
	string_destroy(resolver->tmpStringBuf);
	map_destroy(resolver->builtinsFn);
	arena_destroy(resolver->arena);
	allocator_free(resolver->allocator, resolver);
}
