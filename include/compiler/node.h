#pragma once

#include "shic/types/any.h"
#include "shic/container/dynlist.h"
#include "compiler/token.h"
#include "compiler/type.h"

typedef enum : u8 {
	NODE_INVALID,
	NODE_TYPENAME,
	NODE_FN,
	NODE_ARG,
	NODE_BLOCK,
	NODE_LET,
	NODE_COND,
	NODE_LOOP,
	NODE_BREAK,
	NODE_CONTINUE,
	NODE_RETURN,
	NODE_CALL,
	NODE_BUILTIN,
	NODE_BINARY,
	NODE_LUNARY,
	NODE_RUNARY,
	NODE_ACCESS,
	NODE_TYPE,
	NODE_CAST,
	NODE_VAR,
	NODE_VALUE,
	NODE_REST,
	NODE_MATCH
} NodeKind;

typedef struct node Node;

typedef struct {
	StringView name;
	Dynlist(Node *) args;
	Node *returnType;
	Node *block;
	bool isExtern;
} NodeFn;

typedef struct {
	StringView name;
	Node *definition;
} NodeTypename;

typedef struct {
	StringView name;
	Node *type;
} NodeArg;

typedef struct {
	Dynlist(Node *) nodes;
} NodeBlock;

typedef struct {
	StringView name;
	Node *type;
	Node *expr;
	bool isMutable;

	bool isPattern;
	struct {
		enum {
			NODELET_PATTERN_TUPLE,
			NODELET_PATTERN_STRUCT,
		} kind;
		struct {
			struct { bool isVariadic; u64 before, after; } tuple;
		};
	} pattern;
} NodeLet;

typedef struct {
	Node *cond;
	Node *then;
	Node *or;
} NodeCond;

typedef struct {
	Node *cond;
	Node *block;
} NodeLoop;

typedef struct {
	Node *value;
} NodeReturn;

typedef struct {
	Node *caller;
	Dynlist(Node *) args;
} NodeCall;

typedef struct {
	enum {
		BUILTIN_ARRAY_SIZE,
		BUILTIN_SLICE,
		BUILTIN_SIZEOF
	} kind;
	union {
		Node *array;
		Node *sizeOf;
		struct { Node *ptr; Node *len; } slice;
	};
} NodeBuiltin;

typedef struct {
	TokenKind op;
	Node *left;
	Node *right;
} NodeBinary;

typedef struct {
	TokenKind op;
	Node *expr;
} NodeUnary;

typedef struct {
	Node *from;
	Node *index;
} NodeAccessArray;

typedef struct {
	enum {
		NODEACCESS_DYN_INDEX,
		NODEACCESS_NAME,
		NODEACCESS_FIX_INDEX,
	} kind;
	Node *from;
	union {
		Node *dynIndex;
		StringView name;
		struct { u64 index; bool fromEnd; } fixIndex;
	};
} NodeAccess;

typedef struct {
	StringView name;
	Node *type;
} NodeTypeStructMember;

typedef struct {
	StringView name;
	Node *value;
} NodeTypeEnumMember;

typedef struct {
	enum {
		NODETYPE_VOID,
		NODETYPE_AUTO,
		NODETYPE_DIRECT,
		NODETYPE_FN,
		NODETYPE_ARRAY,
		NODETYPE_ARRAY_RAW,
		NODETYPE_STRUCT,
		NODETYPE_TUPLE,
		NODETYPE_REF,
		NODETYPE_ENUM,
	} kind;
	union {
		StringView directName;
		struct { Node *retType; Dynlist(Node *) args; } fn;
		struct { Node *elemType; } array;
		struct { bool isUnion; Dynlist(NodeTypeStructMember) members; } strct;
		struct { Dynlist(Node *) types; } tuple;
		struct { Node *type; } ref;
		struct { Node *membersType; Dynlist(NodeTypeEnumMember) members; } enm;
	};
} NodeType;

typedef struct {
	Node *expr;
	Node *type;
} NodeCast;

typedef struct {
	Node *value;
	StringView memberName;
	u64 memberIdx;
	bool isSpread;
} NodeValueStructValue;

typedef struct {
	enum {
		NODEVALUE_DIRECT,
		NODEVALUE_ARRAY,
		NODEVALUE_STRUCT,
		NODEVALUE_TUPLE,
	} kind;
	union {
		Any direct;
		struct { Dynlist(Node *) values; } array;
		struct { bool hasSpread; Dynlist(NodeValueStructValue) values; } strct;
		struct { Dynlist(Node *) values; } tuple;
	};
} NodeValue;

typedef struct {
	enum {
		NODEREST_FIX_INDEX,
		NODEREST_DYN_INDEX
	} kind;
	Node *from;
	union {
		struct { u64 before; u64 after; } fixIndexs;
		struct { Node *start, *end; } dynIndex;		
	};
} NodeRest;

typedef struct {
	enum {
		NODEMATCH_EXPR,
		NODEMATCH_RANGE,
		NODEMATCH_WILDCARD
	} kind;
	union {
		Node *expr;
		struct { Node *start, *end; } range;
	};
} NodeMatchPattern;

typedef struct {
	Dynlist(NodeMatchPattern) patterns;
	Node *value;
} NodeMatchBranch;

typedef struct {
	Node *matchValue;
	Dynlist(NodeMatchBranch) branches;
} NodeMatch;

typedef struct node {
	Allocator *allocator;
	NodeKind kind;
	union {
		NodeFn fn;
		NodeTypename typename;
		NodeArg arg;
		NodeBlock block;
		NodeLet let;
		NodeCond cond;
		NodeLoop loop;
		NodeReturn ret;
		NodeCall call;
		NodeBuiltin callBuiltin;
		NodeBinary binary;
		NodeUnary unary;
		NodeAccess access;
		NodeType type;
		NodeCast cast;
		StringView var;
		NodeValue value;
		NodeRest rest;
		NodeMatch match;
	};
	bool isMutable;
	bool isLValue;
	Type *solvedType;
	const Token *token;
} Node;

Node *node_create(Allocator *allocator, NodeKind kind);
void node_dump(const Node *node);
void node_destroyInner(Node *node);
void node_destroy(Node *node);
