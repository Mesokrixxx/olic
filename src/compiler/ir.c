#include "compiler/ir.h"
#include <llvm-c/Core.h>
#include <llvm-c/Analysis.h>
#include "shic/container/map.h"
#include "shic/debug/assert.h"
#include "shic/io/print.h"
#include "shic/memory/arena.h"

typedef struct {
	Allocator *allocator;
	LLVMContextRef context;
	LLVMModuleRef module;
	LLVMBuilderRef builder;
	Dynlist(LLVMTypeRef) fnArgsTypesBuf;
	Dynlist(LLVMValueRef) fnArgsValsBuf;
	Arena *arena;
} IRContext;

typedef struct irScope {
	struct irScope *parent;
	Map *values;
} IRScope;

static IRContext *ircontext_create(Allocator *allocator) {
	Dynlist(LLVMTypeRef) fnArgsTypesBuf;
	dynlist_init(allocator, &fnArgsTypesBuf);

	Dynlist(LLVMValueRef) fnArgsValsBuf;
	dynlist_init(allocator, &fnArgsValsBuf);

	Arena *arena = arena_create(allocator, 1024);

	IRContext *ctx = allocator_alloc(allocator, sizeof(IRContext));
	*ctx = (IRContext){
		.allocator = allocator,
		.fnArgsTypesBuf = fnArgsTypesBuf,
		.fnArgsValsBuf = fnArgsValsBuf,
		.arena = arena
	};

	ctx->context = LLVMContextCreate();
	ctx->module = LLVMModuleCreateWithNameInContext("oli-ir", ctx->context);
	ctx->builder = LLVMCreateBuilderInContext(ctx->context);
	return ctx;
}

static void ircontext_destroy(IRContext *ctx) {
	if (!ctx)
		return ;
	arena_destroy(ctx->arena);
	dynlist_destroy(ctx->fnArgsValsBuf);
	dynlist_destroy(ctx->fnArgsTypesBuf);
	LLVMDisposeBuilder(ctx->builder);
	LLVMDisposeModule(ctx->module);
	LLVMContextDispose(ctx->context);
	allocator_free(ctx->allocator, ctx);
}

static IRScope *irscope_create(IRContext *context, IRScope *parent) {
	Map *values = map_create(allocator(context->arena),
		sizeof(StringView), sizeof(LLVMValueRef),
		map_stringviewHash, map_stringviewCmp);

	IRScope *scope = arena_alloc(context->arena, sizeof(IRScope));
	*scope = (IRScope){
		.parent = parent,
		.values = values,
	};
	
	return scope;
}

static void irscope_add(IRScope *scope, StringView name, LLVMValueRef value) {
	map_insert(scope->values, &name, &value);
}

static LLVMValueRef irscope_get(IRScope *scope, StringView name) {
	LLVMValueRef *valuePtr = map_get(scope->values, &name);

	assert(valuePtr || (!valuePtr && scope->parent),
		"couldn't find '{}'", name);
	return valuePtr ? *valuePtr : irscope_get(scope->parent, name);
}

static LLVMTypeRef typeGetPrimitiveRef(IRContext *ctx, AnyKind kind) {
	switch (kind) {
		case (ANY_BOOL): return LLVMInt1TypeInContext(ctx->context);
		
		case (ANY_CHAR):
		case (ANY_I8):
		case (ANY_U8): return LLVMInt8TypeInContext(ctx->context);

		case (ANY_I16):
		case (ANY_U16): return LLVMInt16TypeInContext(ctx->context);

		case (ANY_I32):
		case (ANY_U32): return LLVMInt32TypeInContext(ctx->context);

		case (ANY_F32): return LLVMFloatTypeInContext(ctx->context);

		case (ANY_I64):
		case (ANY_U64): return LLVMInt64TypeInContext(ctx->context);

		case (ANY_F64): return LLVMDoubleTypeInContext(ctx->context);

		default:
			unreachable();
	}
}

static LLVMTypeRef typeGetStorageRef(IRContext *ctx, Type *type);

static LLVMTypeRef typeGetRef(IRContext *ctx, Type *type) {
	switch (type->kind) {
		case (TYPE_PRIMITIVE):
			return typeGetPrimitiveRef(ctx, type->desc.primitive);

		case (TYPE_FUNCTION):
			LLVMTypeRef retType = typeGetStorageRef(ctx, type->desc.fn.retType);

			dynlist_clear(ctx->fnArgsTypesBuf);
			dynlist_forEach(type->desc.fn.argTypes, it) {
				LLVMTypeRef argType = typeGetStorageRef(ctx, *it.elem);

				dynlist_pushBack(&ctx->fnArgsTypesBuf, &argType);
			}
			return LLVMFunctionType(retType, ctx->fnArgsTypesBuf, dynlist_size(ctx->fnArgsTypesBuf), false);

		case (TYPE_VOID):
			return LLVMVoidTypeInContext(ctx->context);

		case (TYPE_ARRAY):
			LLVMTypeRef fatPointerElems[2] = {
				LLVMPointerTypeInContext(ctx->context, 0),
				LLVMInt64TypeInContext(ctx->context),
			};
			return LLVMStructTypeInContext(ctx->context, fatPointerElems, 2, false);

		default:
			unreachable();
	}
}

static LLVMTypeRef typeGetStorageRef(IRContext *ctx, Type *type) {
	switch (type->kind) {
		case (TYPE_FUNCTION):
			return LLVMPointerTypeInContext(ctx->context, 0);

		default:
			return typeGetRef(ctx, type);
	}
}

static bool typeIsFloat(LLVMTypeRef tref) {
	LLVMTypeKind kind = 
		LLVMGetTypeKind(tref);
	return kind == LLVMFloatTypeKind || kind == LLVMDoubleTypeKind;
}

static LLVMValueRef node_translate(IRContext *ctx, const Node *node, IRScope *scope, bool needAddr) {
	switch (node->kind) {
		case (NODE_FN):
			LLVMTypeRef fnTref = typeGetRef(ctx, node->solvedType);			
			LLVMValueRef fn = 
				LLVMAddFunction(ctx->module, "", fnTref);
			LLVMSetValueName2(fn, node->fn.name.str, node->fn.name.len);

			irscope_add(scope, node->fn.name, fn);

			if (!node->fn.block)
				return nullptr;

			LLVMBasicBlockRef fnBlock = 
				LLVMAppendBasicBlockInContext(ctx->context, fn, "fn-block");
			LLVMPositionBuilderAtEnd(ctx->builder, fnBlock);

			IRScope *argScope = irscope_create(ctx, scope);
			dynlist_forEach(node->fn.args, it) {
				const Node *current = *it.elem;

				LLVMValueRef argAlloca = 
					LLVMBuildAlloca(ctx->builder, typeGetStorageRef(ctx, node->fn.args[it.idx]->solvedType), "");
				LLVMSetValueName2(argAlloca, current->arg.name.str, current->arg.name.len);
				LLVMBuildStore(ctx->builder, LLVMGetParam(fn, it.idx), argAlloca);
				irscope_add(argScope, current->arg.name, argAlloca);
			}
			node_translate(ctx, node->fn.block, argScope, false);
			return nullptr;

		case (NODE_BLOCK):
			IRScope *blockScope = irscope_create(ctx, scope);

			dynlist_forEach(node->block.nodes, it) {
				const Node *current = *it.elem;

				node_translate(ctx, current, blockScope, false);
				if (current->kind == NODE_RETURN)
					break ;
			}
			return nullptr;

		case (NODE_LET):
			LLVMValueRef newVarAlloca = 
				LLVMBuildAlloca(ctx->builder, typeGetStorageRef(ctx, node->solvedType), "");
			LLVMSetValueName2(newVarAlloca, node->let.declName.str, node->let.declName.len);
			
			if (node->let.expr) {
				LLVMValueRef newVarRef = 
					node_translate(ctx, node->let.expr, scope, false);
				LLVMBuildStore(ctx->builder, newVarRef, newVarAlloca);
			}
			irscope_add(scope, node->let.declName, newVarAlloca);
			return nullptr;

		case (NODE_RETURN):
			if (node->ret.value) {
				LLVMBuildRet(
					ctx->builder, 
					node_translate(ctx, node->ret.value, scope, false));
			}
			else
				LLVMBuildRetVoid(ctx->builder);
			return nullptr;

		case (NODE_CALL):
			LLVMValueRef callFn = node_translate(ctx, node->call.caller, scope, true);
			
			dynlist_clear(ctx->fnArgsValsBuf);
			dynlist_forEach(node->call.args, it) {
				LLVMValueRef arg = node_translate(ctx, *it.elem, scope, false);

				dynlist_pushBack(&ctx->fnArgsValsBuf, &arg);
			}

			return 
				LLVMBuildCall2(ctx->builder, 
					typeGetRef(ctx, node->call.caller->solvedType), callFn, 
					ctx->fnArgsValsBuf, dynlist_size(ctx->fnArgsValsBuf), 
					"call-tmp");

		case (NODE_BINARY):
			LLVMValueRef lval = node_translate(ctx, node->binary.left, scope,  node->binary.op == TOKEN_ASSIGN);
			LLVMValueRef rval = node_translate(ctx, node->binary.right, scope, false);

			bool isDecimal = type_isDecimal(node->solvedType);
			bool isSigned = type_isSigned(node->solvedType);

			switch (node->binary.op) {
				case (TOKEN_ADD):
					if (isDecimal)
						return LLVMBuildFAdd(ctx->builder, lval, rval, "fadd-tmp");
					return LLVMBuildAdd(ctx->builder, lval, rval, "add-tmp");

				case (TOKEN_SUB):
					if (isDecimal)
						return LLVMBuildFSub(ctx->builder, lval, rval, "fsub-tmp");
					return LLVMBuildSub(ctx->builder, lval, rval, "sub-tmp");

				case (TOKEN_STAR):
					if (isDecimal)
						return LLVMBuildFMul(ctx->builder, lval, rval, "fmul-tmp");
					return LLVMBuildMul(ctx->builder, lval, rval, "mul-tmp");

				case (TOKEN_SLASH):
					if (isDecimal)
						return LLVMBuildFDiv(ctx->builder, lval, rval, "fdiv-tmp");
					else if (isSigned)
						return LLVMBuildSDiv(ctx->builder, lval, rval, "sdiv-tmp");
					return LLVMBuildUDiv(ctx->builder, lval, rval, "udiv-tmp");

				case (TOKEN_ASSIGN):
					LLVMBuildStore(ctx->builder, rval, lval);
					return rval;

				default:
					unreachable();
			}

		case (NODE_LUNARY):
			switch (node->unary.op) {
				default:
					unreachable();
			}

		case (NODE_RUNARY):
			switch (node->unary.op) {
				default:
					unreachable();
			}

		case (NODE_CAST):
			LLVMValueRef castExpr = node_translate(ctx, node->cast.expr, scope, false);
		
			Type *srcCast = node->cast.expr->solvedType;
			Type *dstCast = node->solvedType;

			if (type_eq(srcCast, dstCast))
				return castExpr;

			LLVMTypeRef srcRef = typeGetRef(ctx, srcCast);
			LLVMTypeRef dstRef = typeGetRef(ctx, dstCast);

			if (srcRef == dstRef)
				return castExpr;

			bool srcIsF = typeIsFloat(srcRef);
			bool dstIsF = typeIsFloat(dstRef);
			
			if (!srcIsF && !dstIsF)
				return LLVMBuildIntCast2(ctx->builder, castExpr, dstRef, type_isSigned(srcCast), "integer-cast");

			if (srcIsF && dstIsF)
				return LLVMBuildFPCast(ctx->builder, castExpr, dstRef, "decimal-cast");

			if (!srcIsF) {
				return type_isSigned(srcCast)
					? LLVMBuildSIToFP(ctx->builder, castExpr, dstRef, "sint-decimal-cast")
					: LLVMBuildUIToFP(ctx->builder, castExpr, dstRef, "uint-decimal-cast");
			}

			return type_isSigned(dstCast)
				? LLVMBuildFPToSI(ctx->builder, castExpr, dstRef, "decimal-sint-cast")
				: LLVMBuildFPToUI(ctx->builder, castExpr, dstRef, "decimal-uint-cast");

		case (NODE_VAR):
			LLVMValueRef var = irscope_get(scope, node->var);
			
			if (needAddr)
				return var;
			return LLVMBuildLoad2(ctx->builder, typeGetStorageRef(ctx, node->solvedType), var, "load-tmp");

		case (NODE_VALUE):
			LLVMTypeRef valueTypeRef = typeGetRef(ctx, node->solvedType);

			switch (node->value.kind) {				
				case (ANY_I8):
				case (ANY_I16):
				case (ANY_I32):
				case (ANY_I64):
					return LLVMConstInt(valueTypeRef, node->value.signedInt, true);

				case (ANY_BOOL):
					return LLVMConstInt(valueTypeRef, node->value.boolean, false);

				case (ANY_CHAR):
					return LLVMConstInt(valueTypeRef, node->value.c, false);

				case (ANY_U8):
				case (ANY_U16):
				case (ANY_U32):
				case (ANY_U64):
					return LLVMConstInt(valueTypeRef, node->value.unsignedInt, false);

				case (ANY_F32):
				case (ANY_F64):
					return LLVMConstReal(valueTypeRef, node->value.decimal);

				case (ANY_SV):
					StringView sv = node->value.sv;

					LLVMValueRef stringRef = LLVMConstStringInContext(ctx->context, sv.str, sv.len, true);
					LLVMValueRef stringGlob = LLVMAddGlobal(ctx->module, LLVMTypeOf(stringRef), ".str");

					LLVMSetInitializer(stringGlob, stringRef);
					LLVMSetGlobalConstant(stringGlob, true);

					LLVMValueRef zero = LLVMConstInt(typeGetPrimitiveRef(ctx, ANY_U64), 0, false);
					LLVMValueRef dataPtr = LLVMBuildInBoundsGEP2(ctx->builder, LLVMTypeOf(stringRef), stringGlob, (LLVMValueRef[]){ zero, zero }, 2, "str.data");
					LLVMValueRef fatPointer = LLVMBuildInsertValue(ctx->builder, LLVMGetUndef(valueTypeRef), dataPtr, 0, "str");

					fatPointer = LLVMBuildInsertValue(ctx->builder, fatPointer,
						LLVMConstInt(typeGetPrimitiveRef(ctx, ANY_U64), sv.len, false), 1, "str");
					return fatPointer;

				default: unreachable();
			}

		default:
			unreachable();
	}
}

bool ir_translate(Allocator *allocator, const Parser *parser) {
	IRContext *ctx = ircontext_create(allocator);
	IRScope *mainScope = irscope_create(ctx, nullptr);

	dynlist_forEach(parser->nodes, it) {
		const Node *current = *it.elem;

		node_translate(ctx, current, mainScope, false);
	}

	char *error = nullptr;
	if(LLVMVerifyModule(ctx->module, LLVMReturnStatusAction, &error)) {
		error("{}", error);
		LLVMDisposeMessage(error);
		ircontext_destroy(ctx);
		return false;
	}

	char *ir = LLVMPrintModuleToString(ctx->module);
	log("IR\n{}", ir);
	LLVMDisposeMessage(ir);

	ircontext_destroy(ctx);
	return true;
}
