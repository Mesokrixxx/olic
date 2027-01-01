#include "compiler/type.h"
#include "shic/debug/assert.h"
#include "shic/io/print.h"

static bool primitiveIsNumber(const Type *t) {
	Any tmp = { 
		.kind = t->desc.primitive.type 
	};

	return any_isNumber(tmp) || tmp.kind == ANY_CHAR || tmp.kind == ANY_BOOL;
}

Type *type_create(Allocator *allocator, TypeKind kind) {
	Type *type = allocator_alloc(allocator, sizeof(Type));
	*type = (Type){
		.allocator = allocator,
		.kind = kind,
	};

	switch (kind) {
		case (TYPE_FUNCTION):
			dynlist_init(allocator, &type->desc.fn.argTypes);
			break ;

		case (TYPE_STRUCT):
			dynlist_init(allocator, &type->desc.strct.members);
			break ;

		case (TYPE_TUPLE):
			dynlist_init(allocator, &type->desc.tuple.elemTypes);
			break ;

		default:
			break ;
	}
	return type;
}

Type *type_primitive(Allocator *allocator, AnyKind primitive) {
	Type *type = 
		type_create(allocator, TYPE_PRIMITIVE);
	type->desc.primitive.type = primitive;
	return type;
}

Type *type_function(Allocator *allocator, const TypeDescMutable *retType) {
	Type *type = 
		type_create(allocator, TYPE_FUNCTION);
	type->desc.fn.retType = *retType;
	return type;
}

Type *type_array(Allocator *allocator, Type *elemKind, bool isSized, u64 size) {
	Type *type =
		type_create(allocator, TYPE_ARRAY);
	type->desc.array = (typeof(type->desc.array)){
		.elemType = elemKind,
		.isSized = isSized,
		.size = size,
	};
	return type;
}

Type *type_arrayRaw(Allocator *allocator, Type *elemKind) {
	Type *type =
		type_create(allocator, TYPE_ARRAY_RAW);
	type->desc.array.elemType = elemKind;
	return type;
}

Type *type_struct(Allocator *allocator, bool isUnion) {
	Type *type = 
		type_create(allocator, TYPE_STRUCT);
	type->desc.strct.isUnion = isUnion;
	return type;
}

void type_addTypeAsCstrToString(String *destptr, const Type *t) {
	String tmp;
	string_init(t->allocator, &tmp, nullptr, 32);
	
	switch (t->kind) {
		case (TYPE_PRIMITIVE):
			if (t->desc.primitive.enumId)
				sprint(&tmp, "e{}", t->desc.primitive.enumId);
			else
				sprint(&tmp, "{}", any_kindSV((Any){ .kind = t->desc.primitive.type }));
			break ;

		case (TYPE_ARRAY):
		case (TYPE_ARRAY_RAW):
			sprint(&tmp, "{}", t->kind == TYPE_ARRAY ? "a" : "ar");
			type_addTypeAsCstrToString(&tmp, t->desc.array.elemType);
			break ;

		case (TYPE_TUPLE):
			sprint(&tmp, "t");
			dynlist_forEach(t->desc.tuple.elemTypes, it)
				type_addTypeAsCstrToString(&tmp, *it.elem);
			break ;

		case (TYPE_FUNCTION):
			sprint(&tmp, "{}", t->desc.fn.retType.isMutable ? "fm" : "f");
			type_addTypeAsCstrToString(&tmp, t->desc.fn.retType.type);
			dynlist_forEach(t->desc.fn.argTypes, it) {
				if (it.elem->isMutable)
					string_append(&tmp, 'm');
				type_addTypeAsCstrToString(&tmp, it.elem->type);
			}
			break ;

		case (TYPE_STRUCT):
			if (!t->desc.strct.id) {
				sprint(&tmp, "{}", t->desc.strct.isUnion ? "u" : "st");
				dynlist_forEach(t->desc.strct.members, it) {
					string_appendCstr(&tmp, it.elem->name.str, it.elem->name.len);
					type_addTypeAsCstrToString(&tmp, it.elem->type);
				}
			}
			else {
				sprint(&tmp, "{}{}", 
					t->desc.strct.isUnion ? "u" : "st", t->desc.strct.id);
			}
			break ;

		case (TYPE_REF):
			sprint(&tmp, "r");
			type_addTypeAsCstrToString(&tmp, t->desc.ref.type);
			break ;

		default:
			unreachable();
	}
	string_appendCstr(destptr, tmp);
	string_destroy(tmp);
}

bool type_checkIfEq(const Type *t) {
	switch (t->kind) {
		case (TYPE_PRIMITIVE): 
			return true;
		
		case (TYPE_ARRAY): 
			return type_checkIfEq(t->desc.array.elemType);
		
		case (TYPE_TUPLE):
			dynlist_forEach(t->desc.tuple.elemTypes, it)
				if (!type_checkIfEq(*it.elem))
					return false;
			return true;
		
		default:
			return false;
	}
}

bool type_isAnyArray(const Type *t) {
	return t->kind == TYPE_ARRAY_RAW 
		&& t->desc.array.elemType->kind == TYPE_PRIMITIVE 
		&& t->desc.array.elemType->desc.primitive.type == ANY_U8;
}

bool type_structAddMember(Type *dest, Type *member, StringView name) {
	if (type_structGetMember(dest, name))
		return false;

	dynlist_pushBack(&dest->desc.strct.members, 
		(&(TypeDescStruct){
			.type = member,
			.name = name,
		}));
	return true;
}

Type *type_structGetMember(const Type *t, StringView name) {
	dynlist_forEach(t->desc.strct.members, it) {
		if (stringview_eq(it.elem->name, name))
			return it.elem->type;
	}
	return nullptr;
}

u64 type_structGetMemberIdx(const Type *t, StringView name) {
	dynlist_forEach(t->desc.strct.members, it) {
		if (stringview_eq(it.elem->name, name))
			return it.idx;
	}
	return TYPE_STRUCTMEMBER_IDX_INVALID;
}

void type_tupleAddMember(Type *dest, const Type *t) {
	dynlist_pushBack(&dest->desc.tuple.elemTypes, &t);
}

bool type_isSigned(const Type *t) {
	switch (t->kind) {
		case (TYPE_PRIMITIVE):
			return any_isSignedInt((Any){ .kind = t->desc.primitive.type });

		default:
			return false;
	}
}

bool type_isInteger(const Type *t) {
	switch (t->kind) {
		case (TYPE_PRIMITIVE):
			return any_isInteger((Any){ .kind = t->desc.primitive.type });

		default:
			return false;
	}
}

bool type_isDecimal(const Type *t) {
	switch (t->kind) {
		case (TYPE_PRIMITIVE):
			return any_isDecimal((Any){ .kind = t->desc.primitive.type });

		default:
			return false;
	}
}

bool type_isAuto(const Type *t) {
	return t->kind == TYPE_AUTO;
}

bool type_eq(const Type *t1, const Type *t2) {
	if (t1->kind != t2->kind)
		return false;
	switch (t1->kind) {
		case (TYPE_PRIMITIVE):
			if (t1->desc.primitive.enumId || t2->desc.primitive.enumId)
				return t1->desc.primitive.enumId == t2->desc.primitive.enumId;
			return t1->desc.primitive.type == t2->desc.primitive.type;

		case (TYPE_FUNCTION):
			if (dynlist_size(t1->desc.fn.argTypes) != dynlist_size(t2->desc.fn.argTypes))
				return false;
			if (!type_eq(t1->desc.fn.retType.type, t2->desc.fn.retType.type))
				return false;
			if (t1->desc.fn.retType.type->kind == TYPE_REF) {
				if (t1->desc.fn.retType.isMutable != t2->desc.fn.retType.isMutable)
					return false;
			}
			dynlist_forEach(t1->desc.fn.argTypes, it) {
				TypeDescMutable *current = it.elem;
				TypeDescMutable *t2Arg = &t2->desc.fn.argTypes[it.idx];

				if (current->isMutable != t2Arg->isMutable)
					return false;
				if (!type_eq(current->type, t2Arg->type))
					return false;
			}
			return true;

		case (TYPE_ARRAY):
		case (TYPE_ARRAY_RAW):
			return type_eq(t1->desc.array.elemType, t2->desc.array.elemType);

		case (TYPE_STRUCT):
			if (t1->desc.strct.id || t2->desc.strct.id)
				return t1->desc.strct.id == t2->desc.strct.id;

			if (t1->desc.strct.isUnion != t2->desc.strct.isUnion)
				return false;
		
			if (dynlist_size(t1->desc.strct.members) != dynlist_size(t2->desc.strct.members))
				return false;
			
			if (t1->desc.strct.isUnion) {
				dynlist_forEach(t1->desc.strct.members, it) {
					Type *t2Type = type_structGetMember(t2, it.elem->name);
					
					if (!t2Type)
						return false;
					if (!type_eq(it.elem->type, t2Type))
						return false;
				}
				return true;
			}

			dynlist_forEach(t1->desc.strct.members, it) {
				TypeDescStruct *t2Member = &t2->desc.strct.members[it.idx];

				if (!stringview_eq(it.elem->name, t2Member->name))
					return false;
				if (!type_eq(it.elem->type, t2Member->type))
					return false;
			}
			return true;

		case (TYPE_TUPLE):
			if (dynlist_size(t1->desc.tuple.elemTypes) != dynlist_size(t2->desc.tuple.elemTypes))
				return false;
			dynlist_forEach(t1->desc.tuple.elemTypes, it) {
				Type *t2Type = t2->desc.tuple.elemTypes[it.idx];

				if (!type_eq(*it.elem, t2Type))
					return false;
			}
			return true;

		case (TYPE_REF):
			return type_eq(t1->desc.ref.type, t2->desc.ref.type);

		default:
			return true;
	}
}

static bool rawArrayMatchArray(const Type *arrayElemType, const Type *rawArray) {
	return rawArray->desc.array.elemType == arrayElemType 
		|| (rawArray->desc.array.elemType->kind == TYPE_PRIMITIVE 
			&& rawArray->desc.array.elemType->desc.primitive.type == ANY_U8);
}

bool type_castable(const Type *t1, const Type *t2) {
	if (t1->kind == TYPE_PRIMITIVE && t2->kind == TYPE_PRIMITIVE) {
		if (t2->desc.primitive.enumId)
			return type_eq(t1, t2);
		return primitiveIsNumber(t1) && primitiveIsNumber(t2);
	}

	if ((t1->kind == TYPE_ARRAY || t1->kind == TYPE_ARRAY_RAW) 
			&& t2->kind == TYPE_ARRAY_RAW && rawArrayMatchArray(t1->desc.array.elemType, t2)) {	
		return true;
	}

	if ((t2->kind == TYPE_ARRAY || t2->kind == TYPE_ARRAY_RAW) 
			&& t1->kind == TYPE_ARRAY_RAW && rawArrayMatchArray(t2->desc.array.elemType, t1)) {
		return true;
	}

	return type_eq(t1, t2);
}

Type *type_common(Type *t1, Type *t2) {
	if (type_eq(t1, t2)) {
		if (t1->kind == TYPE_ARRAY 
				&& (t1->desc.array.isSized != t2->desc.array.isSized 
					|| t1->desc.array.size != t2->desc.array.size)) {
			return type_array(t1->allocator, t1->desc.array.elemType, false, 0);
		}

		return t1;
	}

	if (t1->kind != TYPE_PRIMITIVE || t2->kind != TYPE_PRIMITIVE)
		return nullptr;

	u64 t1EId = t1->desc.primitive.enumId;
	u64 t2EId = t2->desc.primitive.enumId;
	if (t1EId || t2EId) {
		if (t1EId && t2EId)
			return nullptr;
		
		Type *enm = t1EId ? t1 : t2;
		Type *other = t1EId ? t2 : t1;
		Type *under = type_primitive(enm->allocator, enm->desc.primitive.type);
		return type_common(under, other);
	}

	if (!primitiveIsNumber(t1) || !primitiveIsNumber(t2))
		return nullptr;

	Any a1 = (Any){ .kind = t1->desc.primitive.type };
	Any a2 = (Any){ .kind = t2->desc.primitive.type };
	
	u64 w1 = any_numberBitWidth(a1);
	u64 w2 = any_numberBitWidth(a2);
	
	bool dec1 = any_isDecimal(a1);
	bool dec2 = any_isDecimal(a2);

	if (dec1 || dec2) {
		if (dec1 && dec2)
			return w1 > w2 ? t1 : t2;
		return dec1 ? t1 : t2;
	}

	if (w1 != w2)
		return w1 > w2 ? t1 : t2;

	bool s1 = any_isSignedInt(a1);
	bool s2 = any_isSignedInt(a2);
	if (s1 != s2)
		return s1 ? t1 : t2;

	return t1;
}

void type_dump(const Type *t) {
	switch (t->kind) {
		case (TYPE_VOID):
			print("none");
			break ;

		case (TYPE_AUTO):
			print("auto");
			break ;

		case (TYPE_PRIMITIVE):
			StringView kindSv = any_kindSV((Any){ .kind = t->desc.primitive.type });
			if (t->desc.primitive.enumId)
				print("enum<{}>", kindSv);
			else
				print("{}", kindSv);
			break ;

		case (TYPE_FUNCTION):
			print("fn({}", t->desc.fn.retType.isMutable ? "mut " : "");
			type_dump(t->desc.fn.retType.type);
			print(")(");
			dynlist_forEach(t->desc.fn.argTypes, it) {
				TypeDescMutable *current = it.elem;

				if (current->isMutable)
					print("mut ");
				type_dump(current->type);
				if (it.idx + 1 < it.end)
					print(", ");
			}
			print(")");
			break ;

		case (TYPE_ARRAY):
		case (TYPE_ARRAY_RAW):
			type_dump(t->desc.array.elemType);
			print("[");
			if (t->kind == TYPE_ARRAY) {
				if (t->desc.array.isSized)
					print("{}", t->desc.array.size);
			}
			else
				print("*");
			print("]");
			break ;

		case (TYPE_STRUCT):
			print("{}{ ", t->desc.strct.isUnion ? "union " : "");
			dynlist_forEach(t->desc.strct.members, it) {
				print("{}: ", it.elem->name);
				type_dump(it.elem->type);
				if (it.idx + 1 != it.end)
					print(", ");
			}
			print(" }");
			break ;

		case (TYPE_TUPLE):
			print("(");
			dynlist_forEach(t->desc.tuple.elemTypes, it) {
				type_dump(*it.elem);
				if (it.idx + 1 != it.end)
					print(", ");
			}
			print(")");
			break ;

		case (TYPE_REF):
			type_dump(t->desc.ref.type);
			print("&");
			break ;

		default:
			unreachable();
	}
}

void type_destroy(Type *type) {
	if (!type)
		return ;
	switch (type->kind) {
		case (TYPE_FUNCTION):
			dynlist_forEach(type->desc.fn.argTypes, it)
				type_destroy(it.elem->type);
			dynlist_destroy(type->desc.fn.argTypes);
			type_destroy(type->desc.fn.retType.type);
			break ;

		case (TYPE_ARRAY):
		case (TYPE_ARRAY_RAW):
			type_destroy(type->desc.array.elemType);
			break ;

		case (TYPE_STRUCT):
			dynlist_forEach(type->desc.strct.members, it)
				type_destroy(it.elem->type);
			dynlist_destroy(type->desc.strct.members);
			break ;

		case (TYPE_TUPLE):
			dynlist_forEach(type->desc.tuple.elemTypes, it)
				type_destroy(*it.elem);
			dynlist_destroy(type->desc.tuple.elemTypes);
			break ;

		case (TYPE_REF):
			type_destroy(type->desc.ref.type);
			break ;

		default:
			break ;
	}
	allocator_free(type->allocator, type);
}
