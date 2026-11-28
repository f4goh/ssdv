CC      ?= gcc
CXX     ?= g++
CFLAGS  ?= -O2 -Wall -Wextra
CXXFLAGS ?= -O2 -Wall -Wextra -std=c++17

all: ssdv_encode lora_send

ssdv_encode: src/ssdv_encode.cpp src/ssdv.c src/rs8.c
	$(CC) $(CFLAGS) -c src/ssdv.c -o src/ssdv.o
	$(CC) $(CFLAGS) -c src/rs8.c -o src/rs8.o
	$(CXX) $(CXXFLAGS) -Isrc src/ssdv_encode.cpp src/ssdv.o src/rs8.o -o ssdv_encode

lora_send: src/lora_send.cpp src/sx1278_rpi.cpp
	$(CXX) $(CXXFLAGS) -Isrc src/lora_send.cpp src/sx1278_rpi.cpp -o lora_send

clean:
	rm -f src/*.o ssdv_encode lora_send

.PHONY: all clean
