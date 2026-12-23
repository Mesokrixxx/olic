NAME = olic

CC = clang
CFLAGS = -Wall -Wextra -std=c23 -Iinclude
LDFLAGS = -Llib -lshic

SRC += src/main.c
SRC += src/compiler/general.c src/compiler/compileopt.c
SRC += src/compiler/token.c src/compiler/bindingpower.c src/compiler/node.c src/compiler/type.c
SRC += src/compiler/lexer.c
SRC += src/compiler/parser.c src/compiler/resolver.c
SRC += src/compiler/ir.c

DEBUG ?= 1
ifeq ($(DEBUG),1)
	CFLAGS += -g3 -O0
	LDFLAGS += -g
else
	CFLAGS += -O3
endif

ifeq ($(OS),Windows_NT)
	CFLAGS += -DWINDOWS
	TARGET = $(NAME).exe
	FixPath = $(subst /,\,$1)
	DEL = del /Q /F $(call FixPath,$1) 2>nul || exit 0
else
	UNAME_S = $(shell uname -s)
	TARGET = $(NAME)
	DEL = rm -f $1
	ifeq ($(UNAME_S),Linux)
		CFLAGS += -DLINUX
	endif
	ifeq ($(UNAME_S),Darwin)
		CFLAGS += -DMACOS
	endif
endif

OBJ = $(SRC:.c=.o)

CFLAGS += $(shell llvm-config --cflags)
LDFLAGS += $(shell llvm-config --ldflags --libs)

all: $(NAME) olicrt

olicrt:
	./olic olib/olicrt.oli -c -no-entry -release

$(NAME): $(OBJ)
	$(CC) $(OBJ) $(CFLAGS) -o $(TARGET) $(LDFLAGS)

clean:
	$(call DEL,$(OBJ))

fclean: clean
	$(call DEL,$(TARGET))

re: fclean all

.PHONY: all clean fclean re
