CC := gcc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -pedantic
VM_TOOL ?= ../task1_v6/hlvm_moar6

ifeq ($(OS),Windows_NT)
LDLIBS ?=
RM_FILES = if exist vmapi\libm6bridge.so del /Q vmapi\libm6bridge.so & if exist vmapi\libm6bridge.dylib del /Q vmapi\libm6bridge.dylib & if exist vmapi\m6bridge.dll del /Q vmapi\m6bridge.dll
RM_OUTPUT = if exist output rmdir /S /Q output
else
LDLIBS ?= -ldl
RM_FILES = rm -f vmapi/libm6bridge.so vmapi/libm6bridge.dylib vmapi/m6bridge.dll
RM_OUTPUT = rm -rf output
endif

all: bridge-so

bridge-so:
	$(CC) $(CFLAGS) -fPIC -shared vmapi/m6bridge.c -o vmapi/libm6bridge.so $(LDLIBS)

bridge-win:
	$(CC) $(CFLAGS) -shared vmapi/m6bridge.c -o vmapi/m6bridge.dll

demo-ffi: bridge-so
	luajit app.lua 7 $(VM_TOOL)

demo-lua:
	lua app.lua 7 $(VM_TOOL)

clean:
	$(RM_FILES)
	$(RM_OUTPUT)

.PHONY: all bridge-so bridge-win demo-ffi demo-lua clean
