CC = clang
LD = lld-link

BUILD_DIR ?= build

PEI_TARGET = $(BUILD_DIR)/BiosStateRollbackPei.efi

PEI_CFLAGS = -target i686-pc-windows-msvc -ffreestanding -fno-builtin -fno-stack-protector -fshort-wchar -Wall -Wextra -Werror -Os -DIA32 -DDEBUG_POST
PEI_LDFLAGS = -subsystem:efi_boot_service_driver -entry:RollbackPeiEntry -nodefaultlib -safeseh:no /timestamp:0 /driver /align:32 /filealign:32

all: $(PEI_TARGET)

$(PEI_TARGET): $(BUILD_DIR)/BiosStateRollbackPei.obj | $(BUILD_DIR)
	$(LD) $(PEI_LDFLAGS) -out:$@ $^

$(BUILD_DIR)/BiosStateRollbackPei.obj: BiosStateRollbackPei.c rollback.h | $(BUILD_DIR)
	$(CC) $(PEI_CFLAGS) -c $< -o $@

$(BUILD_DIR):
	mkdir -p $@

clean:
	rm -rf $(BUILD_DIR)

.PHONY: all clean
