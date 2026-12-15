#pragma once

#include "shic/io/file.h"
#include "compiler/resolver.h"
#include "compiler/ir.h"

extern Allocator *g_allocator;
extern File *file;
extern Lexer *lexer;
extern Parser *parser;
extern Resolver *resolver;

void compiler_init();
void compiler_end();
