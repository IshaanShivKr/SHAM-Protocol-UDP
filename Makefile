# Makefile for S.H.A.M. Protocol Client and Server (Linux)

# Compiler and standard flags
CC = gcc
CFLAGS = -Wall -Wextra -g
LDLIBS = -lcrypto
RM = rm -f

# List of executables to build
TARGETS = client server

# --- Build Rules ---

# Default target: build all executables
all: $(TARGETS)

# A generic pattern rule to build any target from its corresponding .c file.
# This rule automatically links the required crypto library.
$(TARGETS): %: %.c sham.h
	$(CC) $(CFLAGS) $< -o $@ $(LDLIBS)


# --- Phony Targets (for commands that don't produce a file) ---
.PHONY: all clean re

# Clean rule: remove all compiled executables
clean:
	$(RM) $(TARGETS)

# Rebuild rule: a shortcut to clean and then build everything again
re: clean all
