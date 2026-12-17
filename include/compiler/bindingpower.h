#pragma once

#include "compiler/token.h"

typedef struct {
	u8 left;
	u8 right;
} BindingPower;

BindingPower bindingpower_prefix(TokenKind kind);
BindingPower bindingpower_postfix(TokenKind kind);
BindingPower bindingpower_infix(TokenKind kind);
