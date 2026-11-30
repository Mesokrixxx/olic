#pragma once

#include "shic/types/any.h"
#include "shic/container/dynlist.h"
#include "compiler/op.h"

typedef enum : u8 {
	NODE_INVALID,
	NODE_FN,
	NODE_ARG,
	NODE_BLOCK,
	NODE_RETURN,
	NODE_BINARY,
	NODE_LUNARY,
	NODE_RUNARY,
	NODE_TYPE,
	NODE_VALUE,
} NodeKind;

typedef struct node Node;

typedef struct {
	StringView name;
	Dynlist(Node *) args;
	Node *returnType;
	Node *block;
} NodeFn;

typedef struct {
	StringView name;
	Node *type;
} NodeArg;

typedef struct {
	Dynlist(Node *) nodes;
} NodeBlock;

typedef struct {
	Node *value;
} NodeReturn;

typedef struct {
	Op op;
	Node *left;
	Node *right;
} NodeBinary;

typedef struct {
	Op op;
	Node *expr;
} NodeUnary;

typedef struct {
	AnyKind kind;
} NodeType;

typedef struct node {
	Allocator *allocator;
	NodeKind kind;
	union {
		NodeFn fn;
		NodeArg arg;
		NodeBlock block;
		NodeReturn ret;
		NodeBinary binary;
		NodeUnary unary;
		NodeType type;
		Any value;
	};
} Node;

Node *node_create(Allocator *allocator, NodeKind kind);
void node_dump(const Node *node);
void node_destroy(Node *node);
