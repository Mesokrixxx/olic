#include "compiler/ir.h"
#include <llvm-c/Core.h>
#include <llvm-c/Analysis.h>
#include <llvm-c/Target.h>
#include <llvm-c/TargetMachine.h>
#include <llvm-c/Transforms/PassBuilder.h>
#include "shic/container/map.h"
#include "shic/debug/assert.h"
#include "shic/error/error.h"
#include "shic/io/print.h"

typedef struct {
	LLVMValueRef value;
	bool isFunction;
} IRValue;

typedef struct irScope {
	struct irScope *parent;
	Map *values;
} IRScope;

static IRScope *irscope_create(IRContext *context, IRScope *parent) {
	Map *values = map_create(allocator(context->arena),
		sizeof(StringView), sizeof(IRValue),
		map_stringviewHash, map_stringviewCmp);

	IRScope *scope = arena_alloc(context->arena, sizeof(IRScope));
	*scope = (IRScope){
		.parent = parent,
		.values = values,
	};
	
	return scope;
}

static void irscope_addVar(IRScope *scope, StringView name, LLVMValueRef alloca) {
	map_insert(scope->values, &name, &(IRValue){ .value = alloca });
}

static void irscope_addFn(IRScope *scope, StringView name, LLVMValueRef fn) {
	map_insert(scope->values, &name, &(IRValue){ .value = fn, .isFunction = true });
}

static IRValue *irscope_get(IRScope *scope, StringView name) {
	IRValue *valuePtr = map_get(scope->values, &name);

	assert(valuePtr || (!valuePtr && scope->parent),
		"couldn't find '{}'", name);
	return valuePtr ? valuePtr : irscope_get(scope->parent, name);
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

static LLVMTypeRef typeGetUnion(IRContext *ctx, Type *type) {
	u64 maxSize = 0;
	u64 maxAlign = 0;
	
	LLVMTypeRef anchor = nullptr;
	u64 anchorSize = 0;

	dynlist_forEach(type->desc.strct.members, it) {
		LLVMTypeRef t = typeGetStorageRef(ctx, it.elem->type);

		u64 size = LLVMABISizeOfType(ctx->dataLayout, t);
		if (size > maxSize)
			maxSize = size;

		u64 align = LLVMABIAlignmentOfType(ctx->dataLayout, t);
		if (align >= maxAlign) {
			if (align == maxAlign && anchorSize < size) {
				anchor = t;
				anchorSize = size;
			}

			else {
				anchor = t;
				anchorSize = size;
				maxAlign = align;
			}
		}
	}
	
	u64 memberCount = anchorSize < maxSize ? 2 : 1;
	LLVMTypeRef *memberTypes = arena_alloc(ctx->arena, sizeof(LLVMTypeRef) * memberCount);

	memberTypes[0] = anchor;
	if (memberCount > 1)
		memberTypes[1] = LLVMArrayType2(typeGetPrimitiveRef(ctx, ANY_U8), maxSize - anchorSize);
	return LLVMStructTypeInContext(ctx->context, memberTypes, memberCount, false);
}

static LLVMTypeRef typeGetRef(IRContext *ctx, Type *type) {
	switch (type->kind) {
		case (TYPE_PRIMITIVE):
			return typeGetPrimitiveRef(ctx, type->desc.primitive.type);

		case (TYPE_FUNCTION):
			LLVMTypeRef retType = typeGetStorageRef(ctx, type->desc.fn.retType.type);
			Dynlist(TypeDescMutable) args = type->desc.fn.argTypes;

			u64 argCount = dynlist_size(args);
			LLVMTypeRef *argTypes = argCount ? 
				arena_alloc(ctx->arena, sizeof(LLVMTypeRef) * argCount) : nullptr;
			
			for (u64 i = 0; i < argCount; i++)
				argTypes[i] = typeGetStorageRef(ctx, args[i].type);
			return LLVMFunctionType(retType, argTypes, argCount, false);

		case (TYPE_VOID):
			return LLVMVoidTypeInContext(ctx->context);

		case (TYPE_ARRAY):
			LLVMTypeRef fatPointerElems[2] = {
				LLVMPointerTypeInContext(ctx->context, 0),
				LLVMInt64TypeInContext(ctx->context),
			};
			return LLVMStructTypeInContext(ctx->context, fatPointerElems, 2, false);

		case (TYPE_ARRAY_RAW):
			return LLVMPointerTypeInContext(ctx->context, 0);

		case (TYPE_STRUCT):
			if (type->desc.strct.isUnion)
				return typeGetUnion(ctx, type);

			Dynlist(TypeDescStruct) members = type->desc.strct.members;
			u64 memberCount = dynlist_size(members);

			LLVMTypeRef *memberTypes = memberCount ? 
				arena_alloc(ctx->arena, sizeof(LLVMTypeRef) * memberCount)
				: nullptr;
			for (u64 i = 0; i < memberCount; i++)
				memberTypes[i] = typeGetStorageRef(ctx, members[i].type);
			return LLVMStructTypeInContext(ctx->context, memberTypes, memberCount, false); 

		case (TYPE_TUPLE):
			Dynlist(Type *) types = type->desc.tuple.elemTypes;
			u64 typeCount = dynlist_size(types);

			LLVMTypeRef *typeTRefs = typeCount ?
				arena_alloc(ctx->arena, sizeof(LLVMTypeRef) * typeCount)
				: nullptr;
			for (u64 i = 0; i < typeCount; i++)
				typeTRefs[i] = typeGetStorageRef(ctx, types[i]);
			return LLVMStructTypeInContext(ctx->context, typeTRefs, typeCount, false);

		case (TYPE_REF):
			return LLVMPointerTypeInContext(ctx->context, 0);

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

static LLVMValueRef node_translate(IRContext *ctx, const Node *node, IRScope *scope, bool needAddr);

static void condTranslate(IRContext *ctx, const Node *node, IRScope *scope) {
	LLVMValueRef cond = node_translate(ctx, node->cond.cond, scope, false);
	LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(ctx->builder));

	LLVMBasicBlockRef thenBlock = LLVMAppendBasicBlockInContext(ctx->context, fn, "if.then");
	LLVMBasicBlockRef elseBlock = node->cond.or
		? LLVMAppendBasicBlockInContext(ctx->context, fn, "if.else") : nullptr;
	LLVMBasicBlockRef endBlock = LLVMAppendBasicBlockInContext(ctx->context, fn, "if.end");

	elseBlock = elseBlock ? elseBlock : endBlock;

	LLVMBuildCondBr(ctx->builder, cond, thenBlock, elseBlock);

	LLVMPositionBuilderAtEnd(ctx->builder, thenBlock);
	node_translate(ctx, node->cond.then, scope, false);
	if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(ctx->builder)))
		LLVMBuildBr(ctx->builder, endBlock);

	if (node->cond.or) {
		LLVMPositionBuilderAtEnd(ctx->builder, elseBlock);
		node_translate(ctx, node->cond.or, scope, false);
		if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(ctx->builder)))
			LLVMBuildBr(ctx->builder, endBlock);
	}

	LLVMPositionBuilderAtEnd(ctx->builder, endBlock);
}

static void loopTranslate(IRContext *ctx, const Node *node, IRScope *scope) {
	LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(ctx->builder));

	LLVMBasicBlockRef condBlock = node->loop.cond
		? LLVMAppendBasicBlockInContext(ctx->context, fn, "loop.cond")
		: nullptr;
	LLVMBasicBlockRef bodyBlock = LLVMAppendBasicBlockInContext(ctx->context, fn, "loop.body");
	LLVMBasicBlockRef endBlock  = LLVMAppendBasicBlockInContext(ctx->context, fn, "loop.end");

	LLVMBuildBr(ctx->builder, condBlock ? condBlock : bodyBlock);

	if (condBlock) {
		LLVMPositionBuilderAtEnd(ctx->builder, condBlock);
		
		LLVMValueRef cond = 
			node_translate(ctx, node->loop.cond, scope, false);
		LLVMBuildCondBr(ctx->builder, cond, bodyBlock, endBlock);
	}

	LoopCtx loop = {
		.continueBlock = condBlock ? condBlock : bodyBlock,
		.breakBlock    = endBlock,
	};
	dynlist_pushBack(&ctx->loops, &loop);

	LLVMPositionBuilderAtEnd(ctx->builder, bodyBlock);
	node_translate(ctx, node->loop.block, scope, false);

	if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(ctx->builder)))
		LLVMBuildBr(ctx->builder, loop.continueBlock);

	dynlist_sizeSet(ctx->loops, dynlist_size(ctx->loops) - 1);
	LLVMPositionBuilderAtEnd(ctx->builder, endBlock);
}

static LLVMValueRef valueEqTranslate(IRContext *ctx, Type *type, LLVMValueRef a, LLVMValueRef b, bool neq) {
	switch (type->kind) {
		case (TYPE_PRIMITIVE):
			if (type_isDecimal(type))
				return LLVMBuildFCmp(ctx->builder, neq ? LLVMRealUNE : LLVMRealOEQ, a, b, neq ? "fneq" : "feq");
			return LLVMBuildICmp(ctx->builder, neq ? LLVMIntNE : LLVMIntEQ, a, b, neq ? "neq" : "eq");

		case (TYPE_TUPLE): {
			LLVMValueRef res = nullptr;

			dynlist_forEach(type->desc.tuple.elemTypes, it) {
				LLVMValueRef ea = LLVMBuildExtractValue(ctx->builder, a, it.idx, "t.a");
				LLVMValueRef eb = LLVMBuildExtractValue(ctx->builder, b, it.idx, "t.b");
				LLVMValueRef e = valueEqTranslate(ctx, *it.elem, ea, eb, neq);

				res = res 
					? neq 
						? LLVMBuildOr(ctx->builder, res, e, "t.neq") 
						: LLVMBuildAnd(ctx->builder, res, e, "t.eq") 
					: e;
			}
			return res;
		}

		case TYPE_ARRAY: {
			Type *elemT = type->desc.array.elemType;
			LLVMTypeRef elemRef = typeGetStorageRef(ctx, elemT);
			LLVMTypeRef u64Ty = typeGetPrimitiveRef(ctx, ANY_U64);
			LLVMTypeRef boolTy = LLVMInt1TypeInContext(ctx->context);

			LLVMValueRef dataA = LLVMBuildExtractValue(ctx->builder, a, 0, "a.data");
			LLVMValueRef lenA = LLVMBuildExtractValue(ctx->builder, a, 1, "a.len");
			LLVMValueRef dataB = LLVMBuildExtractValue(ctx->builder, b, 0, "b.data");
			LLVMValueRef lenB = LLVMBuildExtractValue(ctx->builder, b, 1, "b.len");

			LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(ctx->builder));
			LLVMBasicBlockRef pre = LLVMGetInsertBlock(ctx->builder);
			LLVMBasicBlockRef check = LLVMAppendBasicBlockInContext(ctx->context, fn, "arr.eq.check");
			LLVMBasicBlockRef body = LLVMAppendBasicBlockInContext(ctx->context, fn, "arr.eq.body");
			LLVMBasicBlockRef inc = LLVMAppendBasicBlockInContext(ctx->context, fn, "arr.eq.inc");
			LLVMBasicBlockRef end = LLVMAppendBasicBlockInContext(ctx->context, fn, "arr.eq.end");

			LLVMValueRef lenEq = LLVMBuildICmp(ctx->builder, LLVMIntEQ, lenA, lenB, "arr.len.eq");
			LLVMBuildCondBr(ctx->builder, lenEq, check, end);

			LLVMPositionBuilderAtEnd(ctx->builder, check);
			LLVMValueRef idx = LLVMBuildPhi(ctx->builder, u64Ty, "arr.idx");
			LLVMValueRef idx0 = LLVMConstInt(u64Ty, 0, false);
			LLVMValueRef cond = LLVMBuildICmp(ctx->builder, LLVMIntULT, idx, lenA, "arr.more");
			LLVMBuildCondBr(ctx->builder, cond, body, end);

			LLVMPositionBuilderAtEnd(ctx->builder, body);
			LLVMValueRef pa = LLVMBuildInBoundsGEP2(ctx->builder, elemRef, dataA, &idx, 1, "a.elem.ptr");
			LLVMValueRef pb = LLVMBuildInBoundsGEP2(ctx->builder, elemRef, dataB, &idx, 1, "b.elem.ptr");
			LLVMValueRef va = LLVMBuildLoad2(ctx->builder, elemRef, pa, "a.elem");
			LLVMValueRef vb = LLVMBuildLoad2(ctx->builder, elemRef, pb, "b.elem");
			LLVMValueRef elemEq = valueEqTranslate(ctx, elemT, va, vb, true);
			LLVMBasicBlockRef mismatchPred = LLVMGetInsertBlock(ctx->builder);
			LLVMBuildCondBr(ctx->builder, elemEq, end, inc);

			LLVMPositionBuilderAtEnd(ctx->builder, inc);
			LLVMValueRef idxNext = LLVMBuildAdd(ctx->builder, idx, LLVMConstInt(u64Ty, 1, false), "arr.idx.next");
			LLVMBuildBr(ctx->builder, check);

			LLVMValueRef idxVals[2] = { idx0, idxNext };
			LLVMBasicBlockRef idxBlocks[2] = { pre, inc };
			LLVMAddIncoming(idx, idxVals, idxBlocks, 2);

			LLVMPositionBuilderAtEnd(ctx->builder, end);
			LLVMValueRef phi = LLVMBuildPhi(ctx->builder, boolTy, "arr.eq");
			LLVMValueRef f = LLVMConstInt(boolTy, 0, false);
			LLVMValueRef t = LLVMConstInt(boolTy, 1, false);
			LLVMValueRef mismatchVal = neq ? t : f;
			LLVMValueRef equalVal = neq ? f : t;
			LLVMValueRef vals[3] = { mismatchVal, equalVal, mismatchVal };
			LLVMBasicBlockRef blocks[3] = { pre, check, mismatchPred };
			LLVMAddIncoming(phi, vals, blocks, 3);
			return phi;
		}

		default:
			unreachable();
	}
}

static LLVMValueRef comparisonTranslate(IRContext *ctx, TokenKind op, LLVMValueRef lval, LLVMValueRef rval, bool isDecimal, bool isSigned) {
	if (isDecimal) {
		LLVMRealPredicate pred;

		switch (op) {
			case (TOKEN_LR): pred = LLVMRealOLT; break ;
			case (TOKEN_LE): pred = LLVMRealOLE; break ;
			case (TOKEN_GR): pred = LLVMRealOGT; break ;
			case (TOKEN_GE): pred = LLVMRealOGE; break ;
			default: unreachable();
		}
		return LLVMBuildFCmp(ctx->builder, pred, lval, rval, "fcmp-tmp");
	}

	LLVMIntPredicate pred;
	
	switch (op) {
		case (TOKEN_LR): pred = isSigned ? LLVMIntSLT : LLVMIntULT; break ;
		case (TOKEN_LE): pred = isSigned ? LLVMIntSLE : LLVMIntULE; break ;
		case (TOKEN_GR): pred = isSigned ? LLVMIntSGT : LLVMIntUGT; break ;
		case (TOKEN_GE): pred = isSigned ? LLVMIntSGE : LLVMIntUGE; break ;
		default: unreachable();
	}
	return LLVMBuildICmp(ctx->builder, pred, lval, rval, "cmp-tmp");
}

static LLVMValueRef logicalTranslate(IRContext *ctx, const Node *node, IRScope *scope, bool isAnd) {
	LLVMValueRef lval = node_translate(ctx, node->binary.left, scope, false);
	
	LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(ctx->builder));

	LLVMBasicBlockRef entryBlock = LLVMGetInsertBlock(ctx->builder);
	LLVMBasicBlockRef rhsBlock = LLVMAppendBasicBlockInContext(ctx->context, fn, isAnd ? "and.rval" : "or.rval");
	LLVMBasicBlockRef endBlock = LLVMAppendBasicBlockInContext(ctx->context, fn, isAnd ? "and.end" : "or.end");

	LLVMBuildCondBr(ctx->builder, lval,
		isAnd ? rhsBlock : endBlock,
		isAnd ? endBlock : rhsBlock);
	LLVMPositionBuilderAtEnd(ctx->builder, rhsBlock);	

	LLVMValueRef rval = node_translate(ctx, node->binary.right, scope, false);
	
	LLVMBasicBlockRef rhsEndBlock = LLVMGetInsertBlock(ctx->builder);
	LLVMBuildBr(ctx->builder, endBlock);
	LLVMPositionBuilderAtEnd(ctx->builder, endBlock);

	LLVMValueRef phi = LLVMBuildPhi(ctx->builder, typeGetPrimitiveRef(ctx, ANY_BOOL), isAnd ? "and.tmp" : "or.tmp");
	LLVMValueRef shortCircuit = LLVMConstInt(typeGetPrimitiveRef(ctx, ANY_BOOL), isAnd ? 0 : 1, false);
	LLVMValueRef values[2] = { shortCircuit, rval };
	LLVMBasicBlockRef blocks[2] = { entryBlock, rhsEndBlock };
	
	LLVMAddIncoming(phi, values, blocks, 2);
	return phi;
}

static LLVMValueRef binaryTranslate(IRContext *ctx, const Node *node, IRScope *scope) {
	switch (node->binary.op) {
		case (TOKEN_AND): return logicalTranslate(ctx, node, scope, true);
		case (TOKEN_OR): return logicalTranslate(ctx, node, scope, false);
		default: 
			break ;
	}

	LLVMValueRef lval = node_translate(ctx, node->binary.left, scope,  node->binary.op == TOKEN_ASSIGN);
	LLVMValueRef rval = node_translate(ctx, node->binary.right, scope, false);

	bool isDecimal = type_isDecimal(node->solvedType);
	bool isSigned = type_isSigned(node->solvedType);

	switch (node->binary.op) {
		case (TOKEN_NE):
		case (TOKEN_EQ):
			Type *opType = node->binary.left->solvedType;
			if (opType->kind == TYPE_REF)
				opType = opType->desc.ref.type;
			return valueEqTranslate(ctx, opType, lval, rval, node->binary.op == TOKEN_NE);

		case (TOKEN_GR):
		case (TOKEN_GE):
		case (TOKEN_LR):
		case (TOKEN_LE):
			Type *leftType = node->binary.left->solvedType;
			if (leftType->kind == TYPE_REF)
				leftType = leftType->desc.ref.type;
			return comparisonTranslate(ctx, node->binary.op, lval, rval, type_isDecimal(leftType), type_isSigned(leftType));

		case (TOKEN_MODULO):
			return isSigned
				? LLVMBuildSRem(ctx->builder, lval, rval, "smod.tmp")
				: LLVMBuildURem(ctx->builder, lval, rval, "umod.tmp");

		case (TOKEN_BAND):
			return LLVMBuildAnd(ctx->builder, lval, rval, "band.tmp");

		case (TOKEN_BOR):
			return LLVMBuildOr(ctx->builder, lval, rval, "bor.tmp");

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
}

static LLVMValueRef unaryIncDecTranslate(IRContext *ctx, const Node *node, IRScope *scope, bool postfix) {
	LLVMValueRef addr = node_translate(ctx, node->unary.expr, scope, true);

	LLVMTypeRef nodeType = typeGetStorageRef(ctx, node->solvedType);
	bool isDecimal = type_isDecimal(node->solvedType);
	bool isInc = node->unary.op == TOKEN_INC;

	LLVMValueRef old = LLVMBuildLoad2(ctx->builder, nodeType, addr, "inc.old");
	LLVMValueRef one = isDecimal
		? LLVMConstReal(nodeType, 1.0)
		: LLVMConstInt(nodeType, 1, false);

	LLVMValueRef newVal;
	if (isDecimal)
		newVal = isInc ? LLVMBuildFAdd(ctx->builder, old, one, "inc.new")
						: LLVMBuildFSub(ctx->builder, old, one, "dec.new");
	else
		newVal = isInc ? LLVMBuildAdd(ctx->builder, old, one, "inc.new")
						: LLVMBuildSub(ctx->builder, old, one, "dec.new");

	LLVMBuildStore(ctx->builder, newVal, addr);
	return postfix ? old : newVal;
}

static LLVMValueRef lunaryTranslate(IRContext *ctx, const Node *node, IRScope *scope) {
	switch (node->unary.op) {
		case (TOKEN_INC):
		case (TOKEN_DEC):
			return unaryIncDecTranslate(ctx, node, scope, true);

		default:
			unreachable();
	}
}

static LLVMValueRef runaryTranslate(IRContext *ctx, const Node *node, IRScope *scope) {
	switch (node->unary.op) {
		case (TOKEN_INC):
		case (TOKEN_DEC):
			return unaryIncDecTranslate(ctx, node, scope, false);

		default:
			unreachable();
	}
}

static LLVMValueRef fatPointerBuild(IRContext *ctx, Type *arrayType, LLVMValueRef data, LLVMValueRef len) {
	LLVMTypeRef fpType = typeGetRef(ctx, arrayType);
	LLVMValueRef fp = 
		LLVMBuildInsertValue(ctx->builder, LLVMGetUndef(fpType), data, 0, "fp");
	return LLVMBuildInsertValue(ctx->builder, fp, len, 1, "fp");
}

static LLVMValueRef valueDirectTranslate(IRContext *ctx, const Node *node) {
	LLVMTypeRef directType = typeGetRef(ctx, node->solvedType);
	Any direct = node->value.direct;

	switch (direct.kind) {
		case (ANY_I8):
		case (ANY_I16):
		case (ANY_I32):
		case (ANY_I64):
			return LLVMConstInt(directType, direct.signedInt, true);

		case (ANY_BOOL):
			return LLVMConstInt(directType, direct.boolean, false);

		case (ANY_CHAR):
			return LLVMConstInt(directType, direct.c, false);

		case (ANY_U8):
		case (ANY_U16):
		case (ANY_U32):
		case (ANY_U64):
			return LLVMConstInt(directType, direct.unsignedInt, false);

		case (ANY_F32):
		case (ANY_F64):
			return LLVMConstReal(directType, direct.decimal);

		case (ANY_SV):
			StringView sv = direct.sv;

			LLVMValueRef stringRef = LLVMConstStringInContext(ctx->context, sv.str, sv.len, true);
			LLVMValueRef stringGlob = LLVMAddGlobal(ctx->module, LLVMTypeOf(stringRef), ".str");

			LLVMSetInitializer(stringGlob, stringRef);
			LLVMSetGlobalConstant(stringGlob, true);

			LLVMValueRef zero = LLVMConstInt(typeGetPrimitiveRef(ctx, ANY_U64), 0, false);
			LLVMValueRef dataPtr = 
				LLVMBuildInBoundsGEP2(
					ctx->builder, 
					LLVMTypeOf(stringRef), stringGlob, 
					(LLVMValueRef[]){ zero, zero }, 2, 
					"str.data");

			return fatPointerBuild(ctx, node->solvedType, dataPtr, 
				LLVMConstInt(typeGetPrimitiveRef(ctx, ANY_U64), sv.len, false));
		
		default:
			unreachable();
	}
}

static LLVMValueRef valueArrayTranslate(IRContext *ctx, const Node *node, IRScope *scope) {
	Dynlist(Node *) values = node->value.array.values;
	u64 valuesCount = dynlist_size(values);
	
	Type *arrType = node->solvedType;
	Type *elemType = arrType->desc.array.elemType;
	
	LLVMTypeRef elemTRef = typeGetStorageRef(ctx, elemType);

	LLVMValueRef size = LLVMConstInt(typeGetPrimitiveRef(ctx, ANY_U64), valuesCount, false);
	LLVMValueRef alloca = LLVMBuildArrayAlloca(ctx->allocaBuilder, elemTRef, size, "arr");

	for (u64 i = 0; i < valuesCount; i++) {
		LLVMValueRef elem = node_translate(ctx, values[i], scope, false);
		LLVMValueRef idx = LLVMConstInt(typeGetPrimitiveRef(ctx, ANY_U64), i, false);
		LLVMValueRef ptr = LLVMBuildInBoundsGEP2(ctx->builder, elemTRef, alloca, &idx, 1, "arr.elem");

		LLVMBuildStore(ctx->builder, elem, ptr);
	}
	return fatPointerBuild(ctx, arrType, alloca, 
		LLVMConstInt(typeGetPrimitiveRef(ctx, ANY_U64), valuesCount, false));
}

static LLVMValueRef valueTranslate(IRContext *ctx, const Node *node, IRScope *scope) {
	switch (node->value.kind) {				
		case (NODEVALUE_DIRECT):
			return valueDirectTranslate(ctx, node);

		case (NODEVALUE_ARRAY):
			return valueArrayTranslate(ctx, node, scope);

		case (NODEVALUE_STRUCT):
			LLVMTypeRef strct = typeGetRef(ctx, node->solvedType);
			
			if (node->solvedType->desc.strct.isUnion) {
				LLVMValueRef tmp = LLVMBuildAlloca(ctx->allocaBuilder, strct, "union.tmp");
				LLVMValueRef val = node_translate(ctx, node->value.strct.values[0].value, scope, false);
				
				LLVMBuildStore(ctx->builder, val, tmp);
				return LLVMBuildLoad2(ctx->builder, strct, tmp, "union.val");
			}

			LLVMValueRef strctValue = LLVMGetUndef(strct);

			dynlist_forEach(node->value.strct.values, it) {
				NodeValueStructValue *structValue = it.elem;

				LLVMValueRef value = 
					node_translate(ctx, structValue->value, scope, false);
				strctValue = LLVMBuildInsertValue(ctx->builder, strctValue, value, structValue->memberIdx, "struct.tmp");
			}
			return strctValue;

		case (NODEVALUE_TUPLE):
			LLVMTypeRef tuple = typeGetRef(ctx, node->solvedType);
			LLVMValueRef tupleValue = LLVMGetUndef(tuple);

			dynlist_forEach(node->value.tuple.values, it) {
				LLVMValueRef value = node_translate(ctx, *it.elem, scope, false);

				tupleValue = LLVMBuildInsertValue(ctx->builder, tupleValue, value, it.idx, "tuple.tmp");
			}
			return tupleValue;

		default: unreachable();
	}
}

static LLVMValueRef builtinTranslate(IRContext *ctx, const Node *node, IRScope *scope) {
	switch (node->callBuiltin.kind) {
		case (BUILTIN_ARRAY_SIZE):
			LLVMValueRef array = 
				node_translate(ctx, node->callBuiltin.array, scope, false);
			return LLVMBuildExtractValue(ctx->builder, array, 1, "len");

		case (BUILTIN_SLICE):
			LLVMValueRef ptr = 
				node_translate(ctx, node->callBuiltin.slice.ptr, scope, false);
			if (node->callBuiltin.slice.ptr->solvedType->kind == TYPE_ARRAY)
				ptr = LLVMBuildExtractValue(ctx->builder, ptr, 0, "slice.data");
			LLVMValueRef len = node_translate(ctx, node->callBuiltin.slice.len, scope, false);
			return fatPointerBuild(ctx, node->solvedType, ptr, len);

		case (BUILTIN_SIZEOF):
			return LLVMSizeOf(typeGetStorageRef(ctx, node->callBuiltin.sizeOf->solvedType));

		default:
			unreachable();
	}
}

static LLVMValueRef castTranslate(IRContext *ctx, const Node *node, IRScope *scope) {
	LLVMValueRef castExpr = node_translate(ctx, node->cast.expr, scope, false);
		
	Type *srcCast = node->cast.expr->solvedType;
	Type *dstCast = node->solvedType;

	if (type_eq(srcCast, dstCast))
		return castExpr;

	LLVMTypeRef srcRef = typeGetRef(ctx, srcCast);
	LLVMTypeRef dstRef = typeGetRef(ctx, dstCast);


	if (srcRef == dstRef)
		return castExpr;

	if (LLVMGetTypeKind(dstRef) == LLVMIntegerTypeKind &&
		LLVMGetIntTypeWidth(dstRef) == 1 &&
		LLVMGetTypeKind(srcRef) == LLVMIntegerTypeKind &&
		LLVMGetIntTypeWidth(srcRef) > 1) {
		return LLVMBuildICmp(ctx->builder, LLVMIntNE, castExpr,
							LLVMConstNull(srcRef), "tobool");
	}

	if (srcCast->kind == TYPE_ARRAY && dstCast->kind == TYPE_ARRAY_RAW)
		return LLVMBuildExtractValue(ctx->builder, castExpr, 0, "raw");

	if (srcCast->kind == TYPE_ARRAY_RAW && dstCast->kind == TYPE_ARRAY) {
		LLVMValueRef fp = 
			LLVMBuildInsertValue(ctx->builder, LLVMGetUndef(dstRef), castExpr, 0, "fp");
		return LLVMBuildInsertValue(ctx->builder, fp, 
				LLVMConstInt(typeGetPrimitiveRef(ctx, ANY_U64), 0, false), 1, "fp");
	}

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
}

static LLVMValueRef accessTranslate(IRContext *ctx, const Node *node, IRScope *scope, bool needAddr) {
	switch (node->access.kind) {
		case (NODEACCESS_DYN_INDEX):
			LLVMTypeRef elemTRef = typeGetStorageRef(ctx, node->solvedType);
			LLVMValueRef fp = node_translate(ctx, node->access.from, scope, false);
			LLVMValueRef data = node->access.from->solvedType->kind == TYPE_ARRAY_RAW ? fp
				: LLVMBuildExtractValue(ctx->builder, fp, 0, "access.data");
			LLVMValueRef index = node_translate(ctx, node->access.dynIndex, scope, false);

			LLVMValueRef elemPtr = LLVMBuildGEP2(ctx->builder, elemTRef, data, &index, 1, "access.ptr");
			
			if (needAddr)
				return elemPtr;
			return LLVMBuildLoad2(ctx->builder, elemTRef, elemPtr, "access.elem");

		case (NODEACCESS_NAME):
			Type *structType = node->access.from->solvedType;
			if (structType->kind == TYPE_REF)
				structType = structType->desc.ref.type;

			if (structType->desc.strct.isUnion) {
				LLVMValueRef basePtr;

				if (!node->access.from->isLValue) {
					basePtr = LLVMBuildAlloca(ctx->allocaBuilder,
						typeGetRef(ctx, structType), "union.tmp");
					LLVMBuildStore(ctx->builder, 
						node_translate(ctx, node->access.from, scope, false), basePtr);
				}
				else
					basePtr = node_translate(ctx, node->access.from, scope, true);

				if (needAddr)
					return basePtr;
				return LLVMBuildLoad2(ctx->builder,
					typeGetStorageRef(ctx, node->solvedType), basePtr, "union.elem");
			}

			u64 idx = type_structGetMemberIdx(structType, node->access.name);
			LLVMTypeRef structRef = typeGetRef(ctx, structType);

			if (needAddr) {
				LLVMValueRef basePtr = 
					node_translate(ctx, node->access.from, scope, true);
				return LLVMBuildStructGEP2(ctx->builder, structRef, basePtr, idx, "field.ptr");
			}

			LLVMValueRef base = 
				node_translate(ctx, node->access.from, scope, false);
			return LLVMBuildExtractValue(ctx->builder, base, idx, "field");

		case (NODEACCESS_FIX_INDEX):
			Type *fixIndexType = node->access.from->solvedType;
			if (fixIndexType->kind == TYPE_REF)
				fixIndexType = fixIndexType->desc.ref.type;
			
			switch (fixIndexType->kind) {
				case (TYPE_TUPLE):
					LLVMValueRef fixIndexFromTuple = node_translate(ctx, node->access.from, scope, needAddr);

					if (needAddr) {
						return LLVMBuildStructGEP2(
							ctx->builder, typeGetRef(ctx, fixIndexType),
							fixIndexFromTuple, node->access.fixIndex.index, "tuple.elem.ptr");
					}

					return LLVMBuildExtractValue(
						ctx->builder, fixIndexFromTuple, 
						node->access.fixIndex.index, "tuple.elem");

				case (TYPE_ARRAY):
					LLVMValueRef fixIndexFromArray = 
						node_translate(ctx, node->access.from, scope, false);

					LLVMTypeRef elemRef = typeGetRef(ctx, fixIndexType->desc.array.elemType);
					LLVMValueRef data = LLVMBuildExtractValue(ctx->builder, fixIndexFromArray, 0, "array.data");
					LLVMValueRef idx = LLVMConstInt(typeGetPrimitiveRef(ctx, ANY_U64), node->access.fixIndex.index, false);

					if (node->access.fixIndex.fromEnd) {
						LLVMValueRef len = LLVMBuildExtractValue(ctx->builder, fixIndexFromArray, 1, "array.len");
						idx = LLVMBuildSub(ctx->builder, len, idx, "array.idx");
						idx = LLVMBuildSub(ctx->builder, idx, LLVMConstInt(typeGetPrimitiveRef(ctx, ANY_U64), 1, false), "array.idx");
					}

					LLVMValueRef ptr = LLVMBuildInBoundsGEP2(ctx->builder, elemRef, data, &idx, 1, "array.elem");
					if (needAddr)
						return ptr;
					return LLVMBuildLoad2(ctx->builder, elemRef, ptr, "array.load");

				default:
					unreachable();
			}

		default:
			unreachable();
	}
}

static LLVMValueRef restFixIndexTranslate(IRContext *ctx, const Node *node, IRScope *scope) {
	LLVMValueRef from = node_translate(ctx, node->rest.from, scope, false);
	Type *fromType = node->rest.from->solvedType;

	u64 before = node->rest.fixIndexs.before;
	u64 after = node->rest.fixIndexs.after;

	switch (node->solvedType->kind) {
		case (TYPE_TUPLE):
			u64 tupleSize = dynlist_size(fromType->desc.tuple.elemTypes);
			LLVMValueRef tuple = LLVMGetUndef(typeGetRef(ctx, node->solvedType));

			for (u64 i = before; i + after < tupleSize; i++) {
				LLVMValueRef elem = LLVMBuildExtractValue(ctx->builder, from, i, "rest.elem");

				tuple = LLVMBuildInsertValue(ctx->builder, tuple, elem, i - before, "rest.tmp");
			}
			return tuple;

		case (TYPE_ARRAY):
			LLVMTypeRef elemRef = typeGetRef(ctx, fromType->desc.array.elemType);
			LLVMValueRef data = LLVMBuildExtractValue(ctx->builder, from, 0, "arr.data");
			LLVMValueRef len = LLVMBuildExtractValue(ctx->builder, from, 1, "arr.len");
			
			LLVMValueRef offset = LLVMConstInt(typeGetPrimitiveRef(ctx, ANY_U64), before, false);
			LLVMValueRef newData = 	LLVMBuildInBoundsGEP2(ctx->builder, elemRef, data, &offset, 1, "rest.data");
			LLVMValueRef total = LLVMConstInt(typeGetPrimitiveRef(ctx, ANY_U64), before + after, false);
			LLVMValueRef newLen = LLVMBuildSub(ctx->builder, len, total, "rest.len");
			return fatPointerBuild(ctx, node->solvedType, newData, newLen);
		
		default:
			unreachable();
	}
}

static LLVMValueRef restDynIndexTranslate(IRContext *ctx, const Node *node, IRScope *scope) {
	LLVMValueRef from = node_translate(ctx, node->rest.from, scope, false);
	Type *fromType = node->rest.from->solvedType;

	Node *startNode = node->rest.dynIndex.start;
	Node *endNode = node->rest.dynIndex.end;

	switch (fromType->kind) {
		case (TYPE_ARRAY):
			LLVMValueRef data = LLVMBuildExtractValue(ctx->builder, from, 0, "arr.data");
			LLVMTypeRef elemType = typeGetRef(ctx, fromType->desc.array.elemType);
			
			LLVMValueRef start = startNode 
				? node_translate(ctx, startNode, scope, false) 
				: LLVMConstInt(typeGetPrimitiveRef(ctx, ANY_U64), 0, false);
			LLVMValueRef end = endNode
				? node_translate(ctx, endNode, scope, false)
				: LLVMBuildExtractValue(ctx->builder, from, 1, "arr.len");

			LLVMValueRef newData = LLVMBuildInBoundsGEP2(ctx->builder, elemType, data, &start, 1, "rest.data");
			LLVMValueRef newLen = LLVMBuildSub(ctx->builder, end, start, "rest.len");
			return fatPointerBuild(ctx, node->solvedType, newData, newLen);

		default:
			unreachable();
	}
}

static LLVMValueRef restTranslate(IRContext *ctx, const Node *node, IRScope *scope, bool needAddr) {
	LLVMValueRef val;
	switch (node->rest.kind) {
		case (NODEREST_FIX_INDEX):
			val = restFixIndexTranslate(ctx, node, scope);
			break ;

		case (NODEREST_DYN_INDEX):
			val = restDynIndexTranslate(ctx, node, scope);
			break ;

		default:
			unreachable();
	}

	if (needAddr) {
		LLVMValueRef tmp = 
			LLVMBuildAlloca(ctx->allocaBuilder, typeGetStorageRef(ctx, node->solvedType), "rest.tmp");
		LLVMBuildStore(ctx->builder, val, tmp);
		val = tmp;
	}
	return val;
}

static LLVMValueRef matchPatternCond(IRContext *ctx, const NodeMatchPattern *pat, IRScope *scope, LLVMValueRef val, Type *valType)
{
	bool isDec = type_isDecimal(valType);
	bool isSigned = type_isSigned(valType);

	switch (pat->kind) {
		case NODEMATCH_WILDCARD:
			return LLVMConstInt(LLVMInt1TypeInContext(ctx->context), 1, false);

		case NODEMATCH_EXPR: {
			LLVMValueRef patVal = 
				node_translate(ctx, pat->expr, scope, false);
			return valueEqTranslate(ctx, valType, val, patVal, false);
		}

		case NODEMATCH_RANGE: {
			LLVMValueRef cond = nullptr;
			if (pat->range.start) {
				LLVMValueRef start = 
					node_translate(ctx, pat->range.start, scope, false);
				cond = comparisonTranslate(ctx, TOKEN_GE, val, start, isDec, isSigned);
			}
			if (pat->range.end) {
				LLVMValueRef end = 
					node_translate(ctx, pat->range.end, scope, false);
				LLVMValueRef c = 
					comparisonTranslate(ctx, TOKEN_LE, val, end, isDec, isSigned);
				cond = cond ? LLVMBuildAnd(ctx->builder, cond, c, "match.range") : c;
			}
			return cond;
		}

		default:
			unreachable();
	}
}

static LLVMValueRef matchBranchCond(IRContext *ctx, const NodeMatchBranch *branch, IRScope *scope, LLVMValueRef val, Type *valType)
{
	LLVMValueRef cond = nullptr;
	dynlist_forEach(branch->patterns, it) {
		NodeMatchPattern *pat = it.elem;
		
		LLVMValueRef c = 
			matchPatternCond(ctx, pat, scope, val, valType);
		cond = cond ? LLVMBuildOr(ctx->builder, cond, c, "match.pat") : c;
	}
	return cond;
}

static LLVMValueRef matchTranslate(IRContext *ctx, const Node *node, IRScope *scope) {
	LLVMValueRef val = node_translate(ctx, node->match.matchValue, scope, false);
	
	Type *valType = node->match.matchValue->solvedType;
	if (valType->kind == TYPE_REF)
		valType = valType->desc.ref.type;

	bool returnSomething = node->solvedType->kind != TYPE_VOID;

	LLVMTypeRef matchT = typeGetStorageRef(ctx, node->solvedType);
	LLVMValueRef fn = LLVMGetBasicBlockParent(LLVMGetInsertBlock(ctx->builder));

	LLVMBasicBlockRef endBlock = LLVMAppendBasicBlockInContext(ctx->context, fn, "match.end");
	LLVMBasicBlockRef curCheck = LLVMGetInsertBlock(ctx->builder);

	u64 branchCount = dynlist_size(node->match.branches);
	
	LLVMValueRef *inVals;
	LLVMBasicBlockRef *inBlocks;
	if (returnSomething) {
		inVals = arena_alloc(ctx->arena, sizeof(LLVMValueRef) * branchCount);
		inBlocks = arena_alloc(ctx->arena, sizeof(LLVMBasicBlockRef) * branchCount);
	}

	u64 incoming = 0;
	bool hasWildcard = false;
	dynlist_forEach(node->match.branches, it) {
		NodeMatchBranch *branch = it.elem;
		LLVMBasicBlockRef armBlock = LLVMAppendBasicBlockInContext(ctx->context, fn, "match.arm");

		if (dynlist_size(branch->patterns) == 1 && branch->patterns[0].kind == NODEMATCH_WILDCARD) {
			LLVMPositionBuilderAtEnd(ctx->builder, curCheck);
			LLVMBuildBr(ctx->builder, armBlock);
			hasWildcard = true;
		} else {
			LLVMPositionBuilderAtEnd(ctx->builder, curCheck);
			LLVMValueRef cond = matchBranchCond(ctx, branch, scope, val, valType);
			LLVMBasicBlockRef next = LLVMAppendBasicBlockInContext(ctx->context, fn, "match.next");
			LLVMBuildCondBr(ctx->builder, cond, armBlock, next);
			curCheck = next;
		}

		LLVMPositionBuilderAtEnd(ctx->builder, armBlock);
		LLVMValueRef val = node_translate(ctx, branch->value, scope, false);
		LLVMBasicBlockRef pred = LLVMGetInsertBlock(ctx->builder);

		if (!LLVMGetBasicBlockTerminator(pred)) {
			LLVMBuildBr(ctx->builder, endBlock);
			if (returnSomething) {
				inVals[incoming] = val;
				inBlocks[incoming] = pred;
			}
			incoming++;
		}
	}

	if (!hasWildcard) {
		LLVMPositionBuilderAtEnd(ctx->builder, curCheck);
		LLVMBuildUnreachable(ctx->builder);
	}

	LLVMPositionBuilderAtEnd(ctx->builder, endBlock);
	if (!incoming)
		return LLVMGetUndef(matchT);

	if (returnSomething) {
		LLVMValueRef phi = LLVMBuildPhi(ctx->builder, matchT, "match.val");
		LLVMAddIncoming(phi, inVals, inBlocks, incoming);
		return phi;
	}
	return nullptr;
}

static LLVMValueRef node_translate(IRContext *ctx, const Node *node, IRScope *scope, bool needAddr) {
	switch (node->kind) {
		case (NODE_FN):
			LLVMTypeRef fnTref = typeGetRef(ctx, node->solvedType);			
			LLVMValueRef fn = 
				LLVMAddFunction(ctx->module, "", fnTref);
			LLVMSetValueName2(fn, node->fn.name.str, node->fn.name.len);

			irscope_addFn(scope, node->fn.name, fn);

			if (!node->fn.block)
				return nullptr;

			LLVMBasicBlockRef allocaBlock = 
				LLVMAppendBasicBlockInContext(ctx->context, fn, "fn-allocas");
			LLVMBasicBlockRef fnBlock = 
				LLVMAppendBasicBlockInContext(ctx->context, fn, "fn-block");
			LLVMPositionBuilderAtEnd(ctx->allocaBuilder, allocaBlock);
			LLVMPositionBuilderAtEnd(ctx->builder, fnBlock);

			IRScope *argScope = irscope_create(ctx, scope);
			dynlist_forEach(node->fn.args, it) {
				const Node *current = *it.elem;

				LLVMValueRef argAlloca = 
					LLVMBuildAlloca(ctx->allocaBuilder, typeGetStorageRef(ctx, node->fn.args[it.idx]->solvedType), "");
				LLVMSetValueName2(argAlloca, current->arg.name.str, current->arg.name.len);
				LLVMBuildStore(ctx->builder, LLVMGetParam(fn, it.idx), argAlloca);
				irscope_addVar(argScope, current->arg.name, argAlloca);
			}
			node_translate(ctx, node->fn.block, argScope, false);
			
			if (!LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(ctx->builder))) {
				Type *retType = node->solvedType->desc.fn.retType.type;
				if (retType->kind == TYPE_VOID)
					LLVMBuildRetVoid(ctx->builder);
				else
					LLVMBuildRet(ctx->builder, LLVMConstNull(typeGetStorageRef(ctx, retType)));
			}

			LLVMPositionBuilderAtEnd(ctx->builder, allocaBlock);
			LLVMBuildBr(ctx->builder, fnBlock);
			return nullptr;

		case (NODE_TYPENAME):
			return nullptr;

		case (NODE_BLOCK):
			IRScope *blockScope = irscope_create(ctx, scope);

			dynlist_forEach(node->block.nodes, it) {
				if (LLVMGetBasicBlockTerminator(LLVMGetInsertBlock(ctx->builder)))
					break ;
				node_translate(ctx, *it.elem, blockScope, false);
			}
			return nullptr;

		case (NODE_LET):
			LLVMValueRef newVarAlloca = 
				LLVMBuildAlloca(ctx->allocaBuilder, typeGetStorageRef(ctx, node->solvedType), "");
			LLVMSetValueName2(newVarAlloca, node->let.name.str, node->let.name.len);
			
			if (node->let.expr) {
				LLVMValueRef newVarRef = 
					node_translate(ctx, node->let.expr, scope, 
						node->solvedType->kind == TYPE_REF);
				LLVMBuildStore(ctx->builder, newVarRef, newVarAlloca);
			}
			irscope_addVar(scope, node->let.name, newVarAlloca);
			return nullptr;
		
		case (NODE_COND):
			condTranslate(ctx, node, scope);
			return nullptr;

		case (NODE_LOOP):
			loopTranslate(ctx, node, scope);
			return nullptr;

		case (NODE_BREAK):
			LLVMBuildBr(ctx->builder, ctx->loops[dynlist_size(ctx->loops) - 1].breakBlock);
			return nullptr;

		case (NODE_CONTINUE):
			LLVMBuildBr(ctx->builder, ctx->loops[dynlist_size(ctx->loops) - 1].continueBlock);
			return nullptr;

		case (NODE_RETURN):
			if (node->ret.value) {
				LLVMBuildRet(
					ctx->builder, 
					node_translate(ctx, node->ret.value, scope, 
						node->solvedType->kind == TYPE_REF));
			}
			else
				LLVMBuildRetVoid(ctx->builder);
			return nullptr;

		case (NODE_CALL):
			LLVMValueRef callFn = node_translate(ctx, node->call.caller, scope, false);
			LLVMTypeRef callFnType = typeGetRef(ctx, node->call.caller->solvedType);
			
			u64 callArgCount = dynlist_size(node->call.args); 
			LLVMValueRef *args = callArgCount ? 
				arena_alloc(ctx->arena, sizeof(LLVMValueRef) * callArgCount)
				: nullptr;
			
			Type *callFnSolvedType = node->call.caller->solvedType;
			for (u64 i = 0; i < callArgCount; i++) {
				args[i] = node_translate(ctx, node->call.args[i], scope, 
					callFnSolvedType->desc.fn.argTypes[i].type->kind == TYPE_REF);
			}

			LLVMValueRef callResult = 
				LLVMBuildCall2(ctx->builder, 
					callFnType, callFn, args, callArgCount, 
					node->solvedType->kind == TYPE_VOID ? "" : "call-tmp");
			
			if (node->solvedType->kind == TYPE_REF) {
				if (needAddr)
					return callResult;

				return LLVMBuildLoad2(
					ctx->builder, typeGetStorageRef(ctx, node->solvedType->desc.ref.type),
					callResult, "call.ref.value");
			}
			return callResult;

		case (NODE_BUILTIN):
			return builtinTranslate(ctx, node, scope);

		case (NODE_BINARY):
			return binaryTranslate(ctx, node, scope);

		case (NODE_LUNARY):
			return lunaryTranslate(ctx, node, scope);

		case (NODE_RUNARY):
			return runaryTranslate(ctx, node, scope);

		case (NODE_ACCESS):
			return accessTranslate(ctx, node, scope, needAddr);

		case (NODE_CAST):
			return castTranslate(ctx, node, scope);

		case (NODE_VAR):
			IRValue *var = irscope_get(scope, node->var);
			
			if (var->isFunction)
				return var->value;

			LLVMValueRef addr = var->value;
			Type *varType = node->solvedType;
			if (node->solvedType->kind == TYPE_REF) {
				addr = LLVMBuildLoad2(ctx->builder, 
					typeGetStorageRef(ctx, varType), 
					addr, "ref.load");
				varType = node->solvedType->desc.ref.type;
			}

			if (needAddr)
				return addr;
			return LLVMBuildLoad2(ctx->builder, typeGetStorageRef(ctx, varType), addr, "load-tmp");

		case (NODE_VALUE):
			return valueTranslate(ctx, node, scope);

		case (NODE_REST):
			return restTranslate(ctx, node, scope, needAddr);

		case (NODE_MATCH):
			return matchTranslate(ctx, node, scope);

		default:
			unreachable();
	}
}

static void translationBegin(IRContext *ctx) {
	dynlist_clear(ctx->loops);
	arena_clear(ctx->arena);

	if (ctx->module)
		LLVMDisposeModule(ctx->module);
	ctx->module = LLVMModuleCreateWithNameInContext("oli-ir", ctx->context);
	LLVMSetTarget(ctx->module, ctx->triple);
	LLVMSetModuleDataLayout(ctx->module, ctx->dataLayout);
}

IRContext *ircontext_create(Allocator *allocator) {
	Dynlist(LoopCtx) loops;
	dynlist_init(allocator, &loops);

	Arena *arena = arena_create(allocator, 1024);

	IRContext *ctx = allocator_alloc(allocator, sizeof(IRContext));
	*ctx = (IRContext){
		.allocator = allocator,
		.loops = loops,
		.arena = arena
	};

	ctx->context = LLVMContextCreate();
	ctx->builder = LLVMCreateBuilderInContext(ctx->context);
	ctx->allocaBuilder = LLVMCreateBuilderInContext(ctx->context);
	ctx->triple = LLVMGetDefaultTargetTriple();
	
	char *err;
	LLVMTargetRef target;
	if (LLVMGetTargetFromTriple(ctx->triple, &target, &err)) {
		error("target lookup failed: {}", err);
		LLVMDisposeMessage(err);
		unreachable();
	}

	ctx->tm = LLVMCreateTargetMachine(
		target, ctx->triple,
		"generic", "",
		LLVMCodeGenLevelDefault,
		LLVMRelocDefault,
		LLVMCodeModelDefault);
	ctx->dataLayout = LLVMCreateTargetDataLayout(ctx->tm);
	return ctx;
}

void ir_translate(IRContext *ctx, const Parser *parser) {
	translationBegin(ctx);

	IRScope *mainScope = irscope_create(ctx, nullptr);

	dynlist_forEach(parser->nodes, it)
		node_translate(ctx, *it.elem, mainScope, false);
}

bool ir_verify(IRContext *ctx) {
	char *error;
	
	if(LLVMVerifyModule(ctx->module, LLVMReturnStatusAction, &error)) {
		error_set("{}", error);
		LLVMDisposeMessage(error);
		return false;
	}
	return true;
}

void ir_dump(const IRContext *ctx) {
	char *ir = 
		LLVMPrintModuleToString(ctx->module);
	print("{}", ir);
	LLVMDisposeMessage(ir);
}

bool ir_optimize(IRContext *ctx) {
	LLVMPassBuilderOptionsRef pbo = LLVMCreatePassBuilderOptions();
	LLVMErrorRef error = LLVMRunPasses(ctx->module, "default<O3>", ctx->tm, pbo);

	LLVMDisposePassBuilderOptions(pbo);
	if (error) {
		char *errMsg = LLVMGetErrorMessage(error);

		error_set("{}", errMsg);
		LLVMDisposeMessage(errMsg);
		return false;
	}
	return true;
}

bool ir_emit(IRContext *ctx, const char *objPath) {
	char *error;

	if (LLVMTargetMachineEmitToFile(ctx->tm, ctx->module, objPath, LLVMObjectFile, &error)) {
		error_set("{}", error);
		LLVMDisposeMessage(error);
		return false;
	}
	return true;
}

void ircontext_destroy(IRContext *ctx) {
	if (!ctx)
		return ;
	arena_destroy(ctx->arena);
	dynlist_destroy(ctx->loops);
	LLVMDisposeBuilder(ctx->allocaBuilder);
	LLVMDisposeBuilder(ctx->builder);
	LLVMDisposeMessage(ctx->triple);
	LLVMDisposeTargetMachine(ctx->tm);
	if (ctx->module)
		LLVMDisposeModule(ctx->module);
	LLVMContextDispose(ctx->context);
	allocator_free(ctx->allocator, ctx);
}
