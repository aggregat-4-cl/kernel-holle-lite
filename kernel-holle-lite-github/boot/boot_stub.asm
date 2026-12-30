# Kernel HOLLE Lite - minimal Multiboot/BIOS x86 boot stub
# Signature: Aggregat 4 - Chile
# License: Apache-2.0
#
# Responsibilities:
#   1. Publish the Multiboot v1 header in the first 8 KiB of the image.
#   2. Read the memory map summary supplied by the loader.
#   3. Zero and reserve the static physical arena [0x00100000, 0x00900000),
#      clipped to the physical RAM reported by the loader.
#   4. Keep the host disk untouched (Zero-Touch Host Protection).
#   5. Transfer control to the Othila 64 kernel runtime entry.

.intel_syntax noprefix

.section .multiboot, "a"
.align 4
multiboot_header:
    .long 0x1BADB002                  # Multiboot v1 magic
    .long 0x00000003                  # align modules + memory map
    .long -(0x1BADB002 + 0x00000003)  # checksum

.section .text
.global _start
.extern holle_kernel_entry
.extern holle_host_write_guard
.extern __bss_start
.extern __bss_end

_start:
    cli
    cld

    # Preserve the Multiboot magic (EAX) and info pointer (EBX).
    mov esi, eax
    mov ebp, ebx

    # Private stack below the 1 MiB boundary and above the kernel BSS.
    mov esp, 0x0009F000

    # Clear the kernel BSS before any C or Othila runtime state is used.
    mov edi, OFFSET __bss_start
    mov ecx, OFFSET __bss_end
    sub ecx, edi
    xor eax, eax
    rep stosb

    # Zero-Touch Host Protection latch. The kernel never programs a host
    # block device and never emits a disk write; this latch is verified by
    # the kernel before any platform service is enabled.
    mov dword ptr [holle_host_write_guard], 0x5A5A0001

    # Restore the Multiboot information pointer saved at entry.
    mov edi, ebp

    # Default: zero only the first arena page if the loader gave no map.
    mov edx, 0x00100000

    cmp esi, 0x2BADB002
    jne .Lzero_setup
    test edi, edi
    jz .Lzero_setup

    # mem_upper is expressed in KiB above 1 MiB.
    mov ecx, dword ptr [edi + 8]
    # Clamp to the 8 MiB logical arena: 0x00900000 - 0x00100000 = 8192 KiB.
    cmp ecx, 0x2000
    jae .Larena_max
    mov edx, ecx
    shl edx, 10
    add edx, 0x00100000
    jmp .Lzero_setup

.Larena_max:
    mov edx, 0x00900000

.Lzero_setup:
    # Prepare the arena: clear every word in [0x00100000, edx).
    mov ecx, edx
    sub ecx, 0x00100000
    shr ecx, 2
    mov edi, 0x00100000
    xor eax, eax
    rep stosd

    # Hand the usable physical arena end to the C/VM entry.
    push edx
    call holle_kernel_entry
    add esp, 4

.Lhalt:
    cli
    hlt
    jmp .Lhalt

.section .note.GNU-stack,"",@progbits
