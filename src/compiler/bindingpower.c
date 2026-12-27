#include "compiler/bindingpower.h"

#define BP(l, r) (BindingPower){ (l), (r) }

BindingPower bindingpower_prefix(TokenKind kind) {
	switch (kind) {
		case (TOKEN_INC):
		case (TOKEN_DEC): return BP(0, 50);

		default: return BP(0, 0);
	}
}

BindingPower bindingpower_postfix(TokenKind kind) {
	switch (kind) {
		case (TOKEN_LPAREN): return BP(100, 0);

		case (TOKEN_LBRACKET): return BP(100, 0);

		case (TOKEN_AS): return BP(100, 0);

		case (TOKEN_INC):
		case (TOKEN_DEC): return BP(100, 0);

		case (TOKEN_DOT): return BP(100, 0);

		default: return BP(0, 0);
	}
}

BindingPower bindingpower_infix(TokenKind kind) {
	switch (kind) {
		case (TOKEN_ASSIGN): return BP(1, 2);
		
		case (TOKEN_AND):
		case (TOKEN_OR): return BP(5, 6);

		case (TOKEN_GR):
		case (TOKEN_GE):
		case (TOKEN_LR):
		case (TOKEN_LE): return BP(10, 11);
		case (TOKEN_EQ):
		case (TOKEN_NE): return BP(12, 13);

		case (TOKEN_BAND):
		case (TOKEN_BOR): return BP(15, 16);

		case (TOKEN_ADD):
		case (TOKEN_SUB): return BP(20, 21);
		
		case (TOKEN_STAR):
		case (TOKEN_SLASH): return BP(25, 26);

		case (TOKEN_MODULO): return BP(30, 31);

		default: return BP(0, 0);
	}
}
