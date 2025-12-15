# Simple NUA SIP Server Makefile

CC = g++
CFLAGS = -Wall -g -O0 -std=c++17
LIBS = -lsofia-sip-ua -lpthread -lconcurrencpp
INCLUDES = -I/home/bobo/project/sofia-sip/sofia-sip/out/include/sofia-sip-1.13 -IE:/code/meeting/base_module/msg_bus/dpd/inc
LIBPATH = -L/home/bobo/project/sofia-sip/sofia-sip/out/lib -LE:/code/meeting/base_module/msg_bus/dpd/lib

TARGET = simple_nuas
SRC = server.cpp

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) $(INCLUDES) -o $@ $< $(LIBPATH) $(LIBS)

# 生成测试语音文件（8kHz 8-bit PCMU）
welcome.pcm:
	echo "生成测试语音文件..."
	dd if=/dev/urandom of=welcome.pcm bs=1600 count=10 2>/dev/null
	echo "生成完成：welcome.pcm (16KB随机数据，约1秒音频)"

clean:
	rm -f $(TARGET) welcome.pcm

run: $(TARGET) welcome.pcm
	./$(TARGET)

.PHONY: all clean run