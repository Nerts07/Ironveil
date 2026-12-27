/*
 * The bridge between the frontend, which speaks Direct3D, and the backend, which speaks Metal.
 *
 * There is one function, iv_call. It takes the number of an operation and a pointer to that operation's parameters.
 * That is also the shape of a Wine unix call, so the same frontend can run in a Windows program later.
 *
 * Rules:
 *  - Only fixed-size numbers, handles and plain structs. Every struct has the same layout on Windows and macOS.
 *  - Memory is passed as a 64-bit address and a size. The receiver does not keep it after the call.
 *  - A handle is a number that only the backend understands. 0 means none.
 *  - Drawing is recorded by the frontend as a stream of iv_cmd_ structs and crosses the bridge once per submission.
 *  - Any thread may call. Two calls must not use one queue or one swap chain's Present in an order that matters
 *    without the caller's own lock.
 */
#ifndef IRONVEIL_BRIDGE_H
#define IRONVEIL_BRIDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t iv_object;
typedef uint64_t iv_address;

typedef int32_t iv_status;
enum {
    IV_OK = 0,
    IV_ERROR_FAILED = -1,
    IV_ERROR_INVALID = -2,       /* the parameters make no sense: a mistake of the program */
    IV_ERROR_UNSUPPORTED = -3,   /* valid, but the backend cannot do it yet */
    IV_ERROR_OUT_OF_MEMORY = -4,
    IV_ERROR_DEVICE_LOST = -5,   /* the GPU failed. Nothing works any more on this device */
    IV_ERROR_NOT_VISIBLE = -6    /* the window shows nothing now, so there was no picture to present to */
};

enum iv_function {
    IV_DEVICE_CREATE,
    IV_DEVICE_STATUS,
    IV_OBJECT_RELEASE,
    IV_QUEUE_CREATE,
    IV_QUEUE_SUBMIT,
    IV_QUEUE_SIGNAL,
    IV_QUEUE_WAIT,
    IV_BUFFER_CREATE,
    IV_TEXTURE_CREATE,
    IV_PIPELINE_CREATE,
    IV_FENCE_CREATE,
    IV_FENCE_VALUE,
    IV_FENCE_SIGNAL,
    IV_FENCE_WAIT,
    IV_SWAPCHAIN_CREATE,
    IV_SWAPCHAIN_PRESENT,
    IV_FUNCTION_COUNT
};

iv_status iv_call(uint32_t function, void *params);

/* ---- Objects ---- */

typedef struct {
    iv_object device;           /* out */
    uint64_t adapter_id;        /* out: the same number for the same GPU */
    uint64_t memory_size;       /* out: bytes a program should stay under */
    char name[64];              /* out: UTF-8 */
} iv_device_create_params;

typedef struct {
    iv_object device;
} iv_device_status_params;      /* the status is the result of the call */

typedef struct {
    iv_object object;           /* any kind of handle */
} iv_object_release_params;

typedef struct {
    iv_object device;
    iv_object queue;            /* out */
} iv_queue_create_params;

/* Memory that both the CPU and the GPU can use. */
typedef struct {
    iv_object device;
    uint64_t size;
    iv_object buffer;           /* out */
    iv_address cpu_address;     /* out: valid until the buffer is released */
    uint64_t gpu_address;       /* out */
} iv_buffer_create_params;

/* A picture that the GPU can draw into. */
typedef struct {
    iv_object device;
    uint32_t width;
    uint32_t height;
    uint32_t format;            /* a DXGI_FORMAT number, here and everywhere below */
    uint32_t reserved;
    iv_object texture;          /* out */
} iv_texture_create_params;

enum { IV_CULL_NONE = 1, IV_CULL_FRONT = 2, IV_CULL_BACK = 3 }; /* the numbers of D3D12_CULL_MODE */

typedef struct {
    iv_object device;
    iv_address vertex_shader;   /* DXIL containers */
    uint64_t vertex_shader_size;
    iv_address pixel_shader;
    uint64_t pixel_shader_size;
    iv_address root_signature;  /* a serialized root signature */
    uint64_t root_signature_size;
    uint32_t target_format;
    uint32_t write_mask;        /* red 1, green 2, blue 4, alpha 8 */
    uint32_t cull_mode;
    uint32_t front_counter_clockwise;
    uint32_t depth_clip;
    uint32_t reserved;
    iv_object pipeline;         /* out */
    char message[256];          /* out: why it failed */
} iv_pipeline_create_params;

/* ---- Fences: a number that only grows, which the CPU and the GPU can both set and wait for ---- */

typedef struct {
    iv_object device;
    uint64_t value;
    iv_object fence;            /* out */
} iv_fence_create_params;

typedef struct {
    iv_object fence;
    uint64_t value;             /* out */
} iv_fence_value_params;

typedef struct {
    iv_object fence;
    uint64_t value;
} iv_fence_signal_params, iv_fence_wait_params; /* a wait returns when the value is reached or the device is lost */

typedef struct {
    iv_object queue;
    iv_object fence;
    uint64_t value;
} iv_queue_signal_params, iv_queue_wait_params;

/* ---- Swap chains ---- */

enum { IV_MAX_BACK_BUFFERS = 16 };

typedef struct {
    iv_object queue;
    uint64_t window;            /* the program's HWND */
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t reserved;
    iv_object swapchain;        /* out */
} iv_swapchain_create_params;

/* Shows a texture in the window, scaled to fit. The texture can be used again right after the call. */
typedef struct {
    iv_object swapchain;
    iv_object texture;
    uint32_t wait_for_display;  /* 1: at most one picture per refresh of the display */
    uint32_t reserved;
} iv_swapchain_present_params;

/* ---- Recorded commands ---- */

typedef struct {
    iv_address commands;        /* iv_cmd_ structs, one after another */
    uint64_t size;
} iv_command_list;

typedef struct {
    iv_object queue;
    iv_address lists;           /* iv_command_list[count] */
    uint32_t count;
    uint32_t reserved;
} iv_queue_submit_params;

enum iv_command_type {
    IV_CMD_SET_TARGET = 1,
    IV_CMD_CLEAR_TARGET,
    IV_CMD_SET_PIPELINE,
    IV_CMD_SET_VIEWPORT,
    IV_CMD_SET_SCISSOR,
    IV_CMD_SET_TOPOLOGY,
    IV_CMD_DRAW,
    IV_CMD_COPY_TEXTURE_TO_BUFFER
};

/* Every command starts with this. The size is that of the whole struct, always a multiple of 8. */
typedef struct {
    uint32_t type;
    uint32_t size;
} iv_cmd_header;

typedef struct { iv_cmd_header header; iv_object texture; } iv_cmd_set_target;  /* 0: no target */
typedef struct { iv_cmd_header header; iv_object texture; float color[4]; } iv_cmd_clear_target;
typedef struct { iv_cmd_header header; iv_object pipeline; } iv_cmd_set_pipeline;
typedef struct { iv_cmd_header header; float x, y, width, height, min_depth, max_depth; } iv_cmd_set_viewport;
typedef struct { iv_cmd_header header; int32_t left, top, right, bottom; } iv_cmd_set_scissor;
typedef struct { iv_cmd_header header; uint32_t topology, reserved; } iv_cmd_set_topology; /* a D3D_PRIMITIVE_TOPOLOGY number */
typedef struct {
    iv_cmd_header header;
    uint32_t vertex_count, instance_count, first_vertex, first_instance;
} iv_cmd_draw;
typedef struct {
    iv_cmd_header header;
    iv_object texture;
    iv_object buffer;
    uint64_t buffer_offset;
    uint32_t row_pitch;         /* bytes from one row to the next in the buffer */
    uint32_t x, y, width, height;
    uint32_t reserved;
} iv_cmd_copy_texture_to_buffer;

#ifdef __cplusplus
}

/* A changed size means that Windows and macOS would read different things. */
static_assert(sizeof(iv_device_create_params) == 88 && sizeof(iv_buffer_create_params) == 40);
static_assert(sizeof(iv_texture_create_params) == 32 && sizeof(iv_pipeline_create_params) == 344);
static_assert(sizeof(iv_queue_signal_params) == 24 && sizeof(iv_swapchain_create_params) == 40);
static_assert(sizeof(iv_swapchain_present_params) == 24 && sizeof(iv_queue_submit_params) == 24);
static_assert(sizeof(iv_cmd_clear_target) == 32 && sizeof(iv_cmd_set_viewport) == 32 && sizeof(iv_cmd_draw) == 24);
static_assert(sizeof(iv_cmd_copy_texture_to_buffer) == 56);
#endif
#endif
