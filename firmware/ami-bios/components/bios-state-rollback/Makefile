CC = clang
LD = lld-link

BUILD_DIR ?= build

DXE_TARGET = $(BUILD_DIR)/BiosStateRollbackDxe.efi
PEI_TARGET = $(BUILD_DIR)/BiosStateRollbackPei.efi

DXE_CFLAGS = -target x86_64-unknown-windows -ffreestanding -fno-builtin -fno-stack-protector -fshort-wchar -mno-red-zone -Wall -Wextra -Werror -Os -DDEBUG_POST
DXE_LDFLAGS = -subsystem:efi_runtime_driver -entry:RollbackDxeEntry -nodefaultlib -safeseh:no /timestamp:0

PEI_CFLAGS = -target i686-pc-windows-msvc -ffreestanding -fno-builtin -fno-stack-protector -fshort-wchar -Wall -Wextra -Werror -Os -DIA32 -DDEBUG_POST
PEI_LDFLAGS = -subsystem:efi_boot_service_driver -entry:RollbackPeiEntry -nodefaultlib -safeseh:no /timestamp:0 /driver /align:32 /filealign:32

all: $(DXE_TARGET) $(PEI_TARGET)

$(DXE_TARGET): $(BUILD_DIR)/BiosStateRollbackDxe.obj | $(BUILD_DIR)
	$(LD) $(DXE_LDFLAGS) -out:$@ $^

$(BUILD_DIR)/BiosStateRollbackDxe.obj: BiosStateRollbackDxe.c rollback.h | $(BUILD_DIR)
	$(CC) $(DXE_CFLAGS) -c $< -o $@

$(PEI_TARGET): $(BUILD_DIR)/BiosStateRollbackPei.obj | $(BUILD_DIR)
	$(LD) $(PEI_LDFLAGS) -out:$@ $^

$(BUILD_DIR)/BiosStateRollbackPei.obj: BiosStateRollbackPei.c rollback.h | $(BUILD_DIR)
	$(CC) $(PEI_CFLAGS) -c $< -o $@

$(BUILD_DIR):
	mkdir -p $@

clean:
	rm -rf $(BUILD_DIR)

.PHONY: all clean
