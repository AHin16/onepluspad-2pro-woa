#pragma once

#define A830_VIDEO_ESCAPE_MAGIC 0x56444543u /* 'VDEC' */

enum {
    A830_VDEC_OP_CREATE        = 1,
    A830_VDEC_OP_DESTROY       = 2,
    A830_VDEC_OP_OPEN          = 3,
    A830_VDEC_OP_SURFACE       = 4,
    A830_VDEC_OP_INPUT         = 5,
    A830_VDEC_OP_COMPLETE      = 6,
    A830_VDEC_OP_CLOSE         = 7,
    A830_VDEC_OP_COMPLETE_WAIT = 8,
    A830_VDEC_OP_INPUT_WAIT    = 9,
    A830_VDEC_OP_DEQUEUE       = 10,
    A830_VDEC_OP_DEQUEUE_WAIT  = 11,
};

typedef struct {
    ULONG Version;
    ULONG Magic;
    ULONG Op;
    ULONG SessionId;
    LONG  Status;
    ULONG InBytes;
    ULONG OutBytes;
    ULONG Reserved;
} A830_VIDEO_ESCAPE;
