/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
/* Relocation-free bytes installed into the fresh image by the controller. */
.section .rodata
.global mwh_image_begin, mwh_image_end
mwh_image_begin:
    mov $350,%eax
    syscall
    cmp $29,%rax
    jne bad
    cmpl $0x24683157,(%rsp)
    jne bad
    cmpl $0x13572468,(%rdi)
    jne bad
    xor %edi,%edi
    mov $60,%eax
    syscall
bad:
    mov $399,%eax
    syscall
    ud2
mwh_image_end:
.section .note.GNU-stack,"",@progbits
