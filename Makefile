# Compiler
CC = g++

# Compiler flags
CFLAGS = -Wall -O2 -std=c++17

# Linker flags
LDFLAGS = -lsofia-sip-ua -lconcurrencpp

# Target executable
TARGET = simple_nuas

# Source files
SRCS = main.cpp common.cpp user_manager.cpp call_manager.cpp sip_handler.cpp

# Object files
OBJS = $(SRCS:.cpp=.o)

# Default target
all: $(TARGET)

# Build target executable
$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $(TARGET) $(OBJS) $(LDFLAGS)

# Compile source files
%.o: %.cpp
	$(CC) $(CFLAGS) -c $< -o $@

# Clean target
clean:
	rm -f $(OBJS) $(TARGET)