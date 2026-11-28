# Windows Dual-Presence Security Harness (Flipper Zero NFC + Bluetooth)
# Build with MinGW-w64: mingw32-make (or make)

CC      = gcc
CFLAGS  = -std=c11 -Wall -Wextra -O2
LDLIBS  = -lbthprops -luser32

TARGET  = harness.exe
SRCS    = main.c sensors.c config.c audit.c flipper_serial.c aes_crypt.c
OBJS    = $(SRCS:.c=.o)

.PHONY: all clean list-bt mock

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

list-bt: $(TARGET)
	./$(TARGET) --list-bt

mock: $(TARGET)
	./$(TARGET) --mock --dry-run

clean:
	cmd /c "del /Q /F *.o $(TARGET) 2>nul" || rm -f *.o $(TARGET)
