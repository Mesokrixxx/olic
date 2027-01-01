#pragma once

#include "shic/types/any.h"
#include "shic/container/string.h"

#define TYPE_STRUCTMEMBER_IDX_INVALID (UINT64_MAX)

#define _TYPE_PRIMITIVE_LIST(X) \
	X("i8", ANY_I8) \
	X("i16", ANY_I16) \
	X("i32", ANY_I32) \
	X("i64", ANY_I64) \
	X("u8", ANY_U8) \
	X("u16", ANY_U16) \
	X("u32", ANY_U32) \
	X("u64", ANY_U64) \
	X("f32", ANY_F32) \
	X("f64", ANY_F64) \
	X("char", ANY_CHAR) \
	X("bool", ANY_BOOL)

typedef enum {
	TYPE_VOID,
	TYPE_AUTO,
	TYPE_PRIMITIVE,
	TYPE_FUNCTION,
	TYPE_ARRAY,
	TYPE_ARRAY_RAW,
	TYPE_STRUCT,
	TYPE_TUPLE,
	TYPE_REF,
} TypeKind;

typedef struct type Type;

typedef struct {
	Type *type;
	bool isMutable;
} TypeDescMutable;

typedef struct {
	StringView name;
	Type *type;
} TypeDescStruct;

typedef union {
	struct { u64 enumId; AnyKind type; } primitive;
	struct { TypeDescMutable retType; Dynlist(TypeDescMutable) argTypes; } fn;
	struct { Type *elemType; bool isSized; u64 size; } array;
	struct { bool isUnion; u64 id; Dynlist(TypeDescStruct) members; } strct;
	struct { Dynlist(Type *) elemTypes; } tuple;
	struct { Type *type; } ref;
} TypeDesc;

typedef struct type {
	Allocator *allocator;
	TypeKind kind;
	TypeDesc desc;
} Type;

Type *type_create(Allocator *allocator, TypeKind kind);
Type *type_primitive(Allocator *allocator, AnyKind primitive);
Type *type_function(Allocator *allocator, const TypeDescMutable *retType);
Type *type_array(Allocator *allocator, Type *elemType, bool isSized, u64 size);
Type *type_arrayRaw(Allocator *allocator, Type *elemType);
Type *type_struct(Allocator *allocator, bool isUnion);
void type_addTypeAsCstrToString(String *destptr, const Type *t);
bool type_checkIfEq(const Type *t);
bool type_isAnyArray(const Type *t);
bool type_structAddMember(Type *dest, Type *member, StringView name);
Type *type_structGetMember(const Type *t, StringView name);
u64 type_structGetMemberIdx(const Type *t, StringView name);
void type_tupleAddMember(Type *dest, const Type *t);
bool type_eq(const Type *t1, const Type *t2);
bool type_isAuto(const Type *t);
bool type_isSigned(const Type *t);
bool type_isInteger(const Type *t);
bool type_isDecimal(const Type *t);
bool type_castable(const Type *t1, const Type *t2);
Type *type_common(Type *t1, Type *t2);
void type_dump(const Type *t);
void type_destroy(Type *type);
