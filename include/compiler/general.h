#pragma once

#include "shic/io/file.h"
#include "compiler/resolver.h"
#include "compiler/ir.h"
#include "compiler/compileopt.h"

extern Allocator *g_allocator;
extern String tmpString;
extern String objPath;
extern String progPath;
extern File *file;
extern Lexer *lexer;
extern Parser *parser;
extern Resolver *resolver;
extern IRContext *ircontext;

void compiler_init();
void compiler_end();
