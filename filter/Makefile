CC      = clang
CFLAGS  = -O2 -Wall -Wextra -arch arm64 $(shell cups-config --cflags)
LDFLAGS = -arch arm64 $(shell cups-config --libs)
TARGET  = rastertosagem
PREFIX  = /usr/libexec/cups/filter

all: $(TARGET)

$(TARGET): rastertosagem.c
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

install: $(TARGET)
	sudo cp $(TARGET) $(PREFIX)/$(TARGET)
	sudo chown root:wheel $(PREFIX)/$(TARGET)
	sudo chmod 555 $(PREFIX)/$(TARGET)

uninstall:
	sudo rm -f $(PREFIX)/$(TARGET)

clean:
	rm -f $(TARGET)

.PHONY: all install uninstall clean
