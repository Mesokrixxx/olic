#pragma once

#include "compiler/parser.h"
#include "shic/container/map.h"
#include "shic/memory/arena.h"
#include "compiler/compileopt.h"

typedef struct {
	Allocator *allocator;
	Arena *arena;
	Type *primitiveTypes[_ANYKIND_COUNT];
	Map *types;
	Map *builtinsFn;
	String tmpStringBuf;
	u64 loopDepth;
} Resolver;

Resolver *resolver_create(Allocator *allocator);
bool resolver_resolve(Resolver *resolver, Parser *parser, const char *filePath, const CompileOptions *opt);
void resolver_destroy(Resolver *resolver);
