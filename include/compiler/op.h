#pragma once

#include "shic/core/macros.h"
#include "shic/types/stringview.h"

#define _OP_LIST(X) \
	X(ASSIGN, "=") \
	X(ADD, "+") \
	X(SUB, "-") \
	X(MUL, "*") \
	X(DIV, "/")

typedef enum {
#define X(ename, _) CONCAT(OP_, ename),
	_OP_LIST(X)
#undef X
	_OP_COUNT
} Op;

StringView op_sv(Op op);
