// The resident protocol library travels inside the plugin (see protocol_shim.h).
    .section .rodata
    .balign 16
    .global lumenShimStart
    .hidden lumenShimStart
lumenShimStart:
    .incbin SHIM_PATH
    .global lumenShimEnd
    .hidden lumenShimEnd
lumenShimEnd:
    .section .note.GNU-stack,"",%progbits
