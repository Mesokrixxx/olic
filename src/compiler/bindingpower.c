#include "compiler/bindingpower.h"

#define BP(l, r) (BindingPower){ (l), (r) }

BindingPower bindingpower_infix(TokenKind kind) {
	switch (kind) {
		case (TOKEN_ASSIGN): return BP(1, 2);
		
		case (TOKEN_ADD):
		case (TOKEN_SUB): return BP(10, 11);
		
		case (TOKEN_STAR):
		case (TOKEN_SLASH): return BP(20, 21);

		default: return BP(0, 0);
	}
}

BindingPower bindingpower_postfix(TokenKind kind) {
	switch (kind) {
		case (TOKEN_LPAREN): return BP(100, 0);

		case (TOKEN_LBRACKET): return BP(100, 0);

		case (TOKEN_AS): return BP(100, 0);

		default: return BP(0, 0);
	}
}
