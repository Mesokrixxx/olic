NAME = olic

CC = clang
CFLAGS = -Wall -Wextra -std=c23 -Iinclude
LDFLAGS = -Llib -lshic

SRC += src/main.c
SRC += src/compiler/token.c src/compiler/bindingpower.c src/compiler/node.c src/compiler/lexer.c src/compiler/parser.c

DEBUG ?= 1
ifeq ($(DEBUG),1)
	CFLAGS += -g3 -O0
	LDFLAGS += -g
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

all: $(NAME)

$(NAME): $(OBJ)
	$(CC) $(OBJ) $(CFLAGS) -o $(TARGET) $(LDFLAGS)

clean:
	$(call DEL,$(OBJ))

fclean: clean
	$(call DEL,$(TARGET))

re: fclean all

.PHONY: all clean fclean re
