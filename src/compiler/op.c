#include "compiler/op.h"

StringView op_sv(Op op) {
	const StringView OP_SVS[] = {
#define X(ename, name) [CONCAT(OP_, ename)] = STRINGVIEW(name),
		_OP_LIST(X)
#undef X
	};

	return OP_SVS[op];
}
