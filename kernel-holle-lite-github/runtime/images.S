# Kernel HOLLE Lite - embedded .himg domain images
# Signature: Aggregat 4 - Chile
# License: Apache-2.0
#
# The four Othila 64 domains and the ABI self-test are assembled by
# hipatia-asm and embedded into the boot image as read-only sections.

.section .rodata.holle_images, "a"
.balign 16

.global holle_img_k0_start
.global holle_img_k0_end
holle_img_k0_start:
    .incbin "build/k0_somatic.himg"
holle_img_k0_end:

.balign 16
.global holle_img_k1_start
.global holle_img_k1_end
holle_img_k1_start:
    .incbin "build/k1_admin.himg"
holle_img_k1_end:

.balign 16
.global holle_img_k2_start
.global holle_img_k2_end
holle_img_k2_start:
    .incbin "build/k2_cognitive.himg"
holle_img_k2_end:

.balign 16
.global holle_img_k3_start
.global holle_img_k3_end
holle_img_k3_start:
    .incbin "build/k3_sensorial.himg"
holle_img_k3_end:

.balign 16
.global holle_img_test_start
.global holle_img_test_end
holle_img_test_start:
    .incbin "build/test_kernel_lite.himg"
holle_img_test_end:

.section .note.GNU-stack,"",@progbits
