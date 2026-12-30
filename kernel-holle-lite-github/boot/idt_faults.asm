# Kernel HOLLE Lite - x86 IDT exception stubs, IRQ0 and fault probes
# Signature: Aggregat 4 - Chile
# License: Apache-2.0
#
# Provides:
#   * 32 exception entry stubs + default vector + PIT IRQ0 stub
#   * holle_isr_table[32] for C IDT installation
#   * holle_fault_probe(domain, kind): triggers #UD (0), #GP (1), #PF (2)
#     and returns to .Lresume after the C fault_box recovers the domain
#   * holle_switch_stack_call(new_esp, fn, arg): private domain stacks

.intel_syntax noprefix

.section .text

.extern holle_fault_box_dispatch
.extern holle_fault_box_prepare
.extern holle_fault_box_complete
.extern holle_pit_irq_dispatch
.extern _rodata_start

.macro ISR_NOERR num
.global holle_isr_\num
holle_isr_\num:
    push 0
    push \num
    jmp holle_isr_common
.endm

.macro ISR_ERR num
.global holle_isr_\num
holle_isr_\num:
    push \num
    jmp holle_isr_common
.endm

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

.global holle_isr_default
holle_isr_default:
    push 0
    push 0xFF
    jmp holle_isr_common

.global holle_isr_irq0
holle_isr_irq0:
    pushad
    call holle_pit_irq_dispatch
    popad
    iret

holle_isr_common:
    pushad
    mov eax, esp
    push eax
    call holle_fault_box_dispatch
    add esp, 4
    popad
    add esp, 8
    iret

.section .rodata
.balign 4
.global holle_isr_table
holle_isr_table:
    .long holle_isr_0,  holle_isr_1,  holle_isr_2,  holle_isr_3
    .long holle_isr_4,  holle_isr_5,  holle_isr_6,  holle_isr_7
    .long holle_isr_8,  holle_isr_9,  holle_isr_10, holle_isr_11
    .long holle_isr_12, holle_isr_13, holle_isr_14, holle_isr_15
    .long holle_isr_16, holle_isr_17, holle_isr_18, holle_isr_19
    .long holle_isr_20, holle_isr_21, holle_isr_22, holle_isr_23
    .long holle_isr_24, holle_isr_25, holle_isr_26, holle_isr_27
    .long holle_isr_28, holle_isr_29, holle_isr_30, holle_isr_31

.section .text

# int holle_fault_probe(uint32_t domain, uint32_t kind)
# kind 0 = #UD, 1 = #GP, 2 = #PF. The C fault_box records the event and
# points the interrupt frame at .Lresume so the faulting domain survives.
.global holle_fault_probe
holle_fault_probe:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    mov eax, dword ptr [ebp + 8]
    mov edx, dword ptr [ebp + 12]
    mov ecx, OFFSET .Lresume
    sub esp, 12
    mov dword ptr [esp], eax
    mov dword ptr [esp + 4], edx
    mov dword ptr [esp + 8], ecx
    call holle_fault_box_prepare
    add esp, 12
    mov eax, dword ptr [ebp + 12]
    cmp eax, 0
    je .Lkind_ud
    cmp eax, 1
    je .Lkind_gp
    cmp eax, 2
    je .Lkind_pf
    cmp eax, 3
    je .Lkind_ro
    jmp .Lresume
.Lkind_ud:
    ud2
    jmp .Lresume
.Lkind_gp:
    int 0xF0
    jmp .Lresume
.Lkind_pf:
    mov eax, dword ptr [0x04000000]
    jmp .Lresume
.Lkind_ro:
    # Supervisor write to read-only kernel .rodata must #PF when CR0.WP=1.
    mov eax, OFFSET _rodata_start
    mov byte ptr [eax], 0x5A
.Lresume:
    call holle_fault_box_complete
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

# uint32_t holle_switch_stack_call(uint32_t new_esp, uint32_t fn, uint32_t arg)
.global holle_switch_stack_call
holle_switch_stack_call:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    mov eax, dword ptr [ebp + 8]
    mov ecx, dword ptr [ebp + 12]
    mov edx, dword ptr [ebp + 16]
    mov ebx, esp
    mov esp, eax
    sub esp, 8
    push edx
    call ecx
    add esp, 4
    mov esp, ebx
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

.section .note.GNU-stack,"",@progbits
