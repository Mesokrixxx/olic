#pragma once

#include "compiler/parser.h"
#include "shic/memory/arena.h"

typedef struct LLVMOpaqueContext *LLVMContextRef;
typedef struct LLVMOpaqueModule *LLVMModuleRef;
typedef struct LLVMOpaqueBuilder *LLVMBuilderRef;
typedef struct LLVMOpaqueBasicBlock *LLVMBasicBlockRef;
typedef struct LLVMOpaqueType *LLVMTypeRef;
typedef struct LLVMOpaqueValue *LLVMValueRef;
typedef struct LLVMOpaqueTargetMachine *LLVMTargetMachineRef;
typedef struct LLVMOpaqueTargetData *LLVMTargetDataRef;

typedef struct {
	LLVMBasicBlockRef continueBlock;
	LLVMBasicBlockRef breakBlock;
} LoopCtx;

typedef struct {
	Allocator *allocator;
	LLVMContextRef context;
	LLVMModuleRef module;
	char *triple;
	LLVMTargetDataRef dataLayout;
	LLVMTargetMachineRef tm;
	LLVMBuilderRef builder;
	LLVMBuilderRef allocaBuilder;
	Dynlist(LoopCtx) loops;
	Dynlist(LLVMTypeRef) structTypesBuf;
	Dynlist(LLVMTypeRef) fnArgsTypesBuf;
	Dynlist(LLVMValueRef) fnArgsValsBuf;
	Arena *arena;
} IRContext;

IRContext *ircontext_create(Allocator *allocator);
void ir_translate(IRContext *ctx, const Parser *parser);
bool ir_verify(IRContext *ctx);
bool ir_optimize(IRContext *ctx);
void ir_dump(const IRContext *ctx);
bool ir_emit(IRContext *ctx, const char *objPath);
void ircontext_destroy(IRContext *ctx);
