/* SPDX-License-Identifier: GPL-2.0-only */
#include "nx_touch.h"

#define NX_GPIO_IO                 4u
#define NX_GPIO_IO_IN              1u
#define NX_GPIO_IO_OUT             2u
#define NX_GPIO_CONFIG_MASK        0x3FFu
#define NX_GPIO_CONFIG_8MA_PULLUP  0x0C3u
#define NX_GPIO_CONFIG_OUTPUT     0x200u

static void
NxSetPollingReset(_In_ NxDeviceContext *Context, _In_ BOOLEAN High)
{
    volatile ULONG *io = (volatile ULONG *)(Context->ResetPinBase + NX_GPIO_IO);
    ULONG value = READ_REGISTER_ULONG(io);
    WRITE_REGISTER_ULONG(io, High ? value | NX_GPIO_IO_OUT : value & ~NX_GPIO_IO_OUT);
}

NTSTATUS
NxConfigurePollingPins(_In_ NxDeviceContext *Context)
{
    volatile ULONG *reset = (volatile ULONG *)Context->ResetPinBase;
    volatile ULONG *irq = (volatile ULONG *)Context->IrqPinBase;
    ULONG reset_control, irq_control, io;

    Context->ResetLowIo = Context->ResetHighIo = MAXULONG;
    Context->MisoIdle = Context->IrqSeen = 0u;
    Context->LastHeader = 0u;
    reset_control = READ_REGISTER_ULONG(reset);
    irq_control = READ_REGISTER_ULONG(irq);
    io = READ_REGISTER_ULONG((volatile ULONG *)(Context->ResetPinBase + NX_GPIO_IO));
    if (reset_control == MAXULONG || irq_control == MAXULONG || io == MAXULONG ||
        READ_REGISTER_ULONG((volatile ULONG *)(Context->IrqPinBase + NX_GPIO_IO)) == MAXULONG) {
        return STATUS_DEVICE_HARDWARE_ERROR;
    }

    if (!Context->SavedPins) {
        Context->SavedResetControl = reset_control;
        Context->SavedResetOutput = io & NX_GPIO_IO_OUT;
        Context->SavedIrqControl = irq_control;
        Context->SavedPins = TRUE;
    }
    NxSetPollingReset(Context, TRUE);
    WRITE_REGISTER_ULONG(reset, (reset_control & ~NX_GPIO_CONFIG_MASK) |
                          NX_GPIO_CONFIG_8MA_PULLUP | NX_GPIO_CONFIG_OUTPUT);
    WRITE_REGISTER_ULONG(irq, (irq_control & ~NX_GPIO_CONFIG_MASK) | NX_GPIO_CONFIG_8MA_PULLUP);
    reset_control = READ_REGISTER_ULONG(reset);
    irq_control = READ_REGISTER_ULONG(irq);
    NxDiagValue(Context, L"NXRstControl", reset_control);
    NxDiagValue(Context, L"NXIrqControl", irq_control);
    if ((reset_control & NX_GPIO_CONFIG_MASK) != (NX_GPIO_CONFIG_8MA_PULLUP | NX_GPIO_CONFIG_OUTPUT) ||
        (irq_control & NX_GPIO_CONFIG_MASK) != NX_GPIO_CONFIG_8MA_PULLUP) {
        return STATUS_DEVICE_HARDWARE_ERROR;
    }
    return STATUS_SUCCESS;
}

void
NxRestorePollingPins(_In_ NxDeviceContext *Context)
{
    if (Context->SavedPins) {
        WRITE_REGISTER_ULONG((volatile ULONG *)Context->IrqPinBase,
                             Context->SavedIrqControl);
        WRITE_REGISTER_ULONG((volatile ULONG *)Context->ResetPinBase,
                             Context->SavedResetControl);
        NxSetPollingReset(Context, Context->SavedResetOutput != 0u);
        Context->SavedPins = FALSE;
    }
}

BOOLEAN
NxPollIrqAsserted(_In_ NxDeviceContext *Context)
{
    return (READ_REGISTER_ULONG((volatile ULONG *)(Context->IrqPinBase + NX_GPIO_IO)) &
            NX_GPIO_IO_IN) == 0u;
}

void
NxDelayMilliseconds(_In_ ULONG Milliseconds)
{
    LARGE_INTEGER interval;
    interval.QuadPart = -((LONGLONG)Milliseconds * 10 * 1000);
    (void)KeDelayExecutionThread(KernelMode, FALSE, &interval);
}

/* Bit 0 means low observed, bit 1 high observed. No pull or direction
 * changes. Sleep between samples at PASSIVE_LEVEL. Short pulses can be missed. */
void
NxWaitAfterReset(_In_ NxDeviceContext *Context, _In_ ULONG Milliseconds)
{
    ULONGLONG start = KeQueryInterruptTime();
    ULONG i;
    for (i = 0u; i <= Milliseconds; ++i) {
        ULONG elapsed, remaining;
        ULONG miso = READ_REGISTER_ULONG((volatile ULONG *)(Context->SpiPinBase + NX_GPIO_IO));
        Context->MisoIdle |= 1u << (miso & NX_GPIO_IO_IN);
        Context->IrqSeen |= NxPollIrqAsserted(Context) ? 1u : 2u;
        elapsed = (ULONG)((KeQueryInterruptTime() - start) / 10000ull);
        if (elapsed >= Milliseconds) {
            break;
        }
        remaining = Milliseconds - elapsed;
        NxDelayMilliseconds(remaining < 5u ? remaining : 5u);
    }
}

NTSTATUS
NxOpenResourceTarget(_In_ WDFIOTARGET Target, _In_ LARGE_INTEGER ConnectionId)
{
    DECLARE_UNICODE_STRING_SIZE(path, RESOURCE_HUB_PATH_SIZE);
    WDF_IO_TARGET_OPEN_PARAMS open_params;
    NTSTATUS status;

    status = RESOURCE_HUB_CREATE_PATH_FROM_ID(&path,
                                               ConnectionId.LowPart,
                                               ConnectionId.HighPart);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_IO_TARGET_OPEN_PARAMS_INIT_OPEN_BY_NAME(&open_params, &path,
                                                GENERIC_READ | GENERIC_WRITE);
    open_params.ShareAccess = 0;
    open_params.CreateDisposition = FILE_OPEN;
    open_params.FileAttributes = FILE_ATTRIBUTE_NORMAL;
    return WdfIoTargetOpen(Target, &open_params);
}

static void
NxInitTimeout(_Out_ WDF_REQUEST_SEND_OPTIONS *Options)
{
    WDF_REQUEST_SEND_OPTIONS_INIT(Options, WDF_REQUEST_SEND_OPTION_TIMEOUT);
    WDF_REQUEST_SEND_OPTIONS_SET_TIMEOUT(Options,
                                         WDF_REL_TIMEOUT_IN_MS(NX_TOUCH_IO_TIMEOUT_MS));
}

static NTSTATUS
NxSpbWrite(_In_ NxDeviceContext *Context,
           _In_reads_bytes_(Length) const uint8_t *Buffer,
           _In_ size_t Length)
{
    WDF_MEMORY_DESCRIPTOR memory;
    WDF_REQUEST_SEND_OPTIONS options;
    ULONG_PTR bytes_transferred = 0;
    NTSTATUS status;

    if (Length == 0u || Length > MAXULONG) {
        return STATUS_INVALID_PARAMETER;
    }
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&memory, (PVOID)Buffer, (ULONG)Length);
    NxInitTimeout(&options);
    status = WdfIoTargetSendWriteSynchronously(Context->SpbTarget,
                                                NULL, &memory, NULL,
                                                &options, &bytes_transferred);
    if (NT_SUCCESS(status) && bytes_transferred != Length) {
        status = STATUS_DEVICE_DATA_ERROR;
    }
    return status;
}

static NTSTATUS
NxSpbRead(_In_ NxDeviceContext *Context,
          _Out_writes_bytes_(Length) uint8_t *Buffer,
          _In_ size_t Length)
{
    WDF_MEMORY_DESCRIPTOR memory;
    WDF_REQUEST_SEND_OPTIONS options;
    ULONG_PTR bytes_transferred = 0;
    NTSTATUS status;

    if (Length == 0u || Length > MAXULONG) {
        return STATUS_INVALID_PARAMETER;
    }
    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&memory, Buffer, (ULONG)Length);
    NxInitTimeout(&options);
    status = WdfIoTargetSendReadSynchronously(Context->SpbTarget,
                                               NULL, &memory, NULL,
                                               &options, &bytes_transferred);
    if (NT_SUCCESS(status) && bytes_transferred != Length) {
        status = STATUS_DEVICE_DATA_ERROR;
    }
    return status;
}

NTSTATUS
NxBusWrite(_In_ NxDeviceContext *Context,
           _In_reads_bytes_(Length) const uint8_t *Buffer,
           _In_ size_t Length)
{
    if (Context->BusBackend == NxBusBackendGeniMmio) {
        return NxGeniWrite(Context, Buffer, Length);
    }
    if (Context->BusBackend == NxBusBackendSpb &&
        Context->SpbTargetOpen) {
        return NxSpbWrite(Context, Buffer, Length);
    }
    return STATUS_DEVICE_NOT_READY;
}

NTSTATUS
NxBusRead(_In_ NxDeviceContext *Context,
          _Out_writes_bytes_(Length) uint8_t *Buffer,
          _In_ size_t Length)
{
    if (Context->BusBackend == NxBusBackendGeniMmio) {
        return NxGeniRead(Context, Buffer, Length);
    }
    if (Context->BusBackend == NxBusBackendSpb &&
        Context->SpbTargetOpen) {
        return NxSpbRead(Context, Buffer, Length);
    }
    return STATUS_DEVICE_NOT_READY;
}

NTSTATUS
NxSetResetPin(_In_ NxDeviceContext *Context, _In_ BOOLEAN High)
{
    UCHAR value = High ? 1u : 0u;
    WDF_MEMORY_DESCRIPTOR input;
    WDF_REQUEST_SEND_OPTIONS options;

    if (Context->PollingMode) {
        ULONG io;
        NxSetPollingReset(Context, High);
        KeStallExecutionProcessor(2u);
        io = READ_REGISTER_ULONG((volatile ULONG *)(Context->ResetPinBase + NX_GPIO_IO));
        if (High) {
            Context->ResetHighIo = io & 3u;
        } else {
            Context->ResetLowIo = io & 3u;
        }
        /* Bit 1 is the latch. Some parts do not mirror an output on bit 0. */
        if (io == MAXULONG || (io & NX_GPIO_IO_OUT) != (High ? NX_GPIO_IO_OUT : 0u)) {
            return STATUS_DEVICE_HARDWARE_ERROR;
        }
        return STATUS_SUCCESS;
    }

    WDF_MEMORY_DESCRIPTOR_INIT_BUFFER(&input, &value, sizeof(value));
    NxInitTimeout(&options);
    return WdfIoTargetSendIoctlSynchronously(Context->ResetTarget,
                                              NULL,
                                              IOCTL_GPIO_WRITE_PINS,
                                              &input,
                                              NULL,
                                              &options,
                                              NULL);
}

NTSTATUS
NxReadWireMessage(_In_ NxDeviceContext *Context,
                  _Out_ SynaTcmMessage *Message)
{
    uint16_t payload_length;
    size_t continuation_length;
    NTSTATUS status;
    int parse_result;

    status = NxBusRead(Context, Context->RxWire,
                       SYNA_TCM_MESSAGE_HEADER_SIZE);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    /* Show the four bytes in wire order, e.g. A5 10 18 00. */
    Context->LastHeader = ((ULONG)Context->RxWire[0] << 24) |
                          ((ULONG)Context->RxWire[1] << 16) |
                          ((ULONG)Context->RxWire[2] << 8) | Context->RxWire[3];
    if (Context->RxWire[0] != SYNA_TCM_MESSAGE_MARKER) {
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }

    payload_length = (uint16_t)((uint16_t)Context->RxWire[2] |
                                ((uint16_t)Context->RxWire[3] << 8));
    if (payload_length > SYNA_TCM_MAX_PAYLOAD_SIZE) {
        return STATUS_BUFFER_OVERFLOW;
    }

    if (payload_length == 0u) {
        Context->RxWire[SYNA_TCM_MESSAGE_HEADER_SIZE] = SYNA_TCM_MESSAGE_PADDING;
    } else {
        continuation_length = (size_t)payload_length + 3u;
        status = NxBusRead(Context, Context->IoScratch, continuation_length);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if (Context->IoScratch[0] != SYNA_TCM_MESSAGE_MARKER ||
            Context->IoScratch[1] != SYNA_STATUS_CONTINUED_READ) {
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
        RtlCopyMemory(&Context->RxWire[SYNA_TCM_MESSAGE_HEADER_SIZE],
                      &Context->IoScratch[2], (size_t)payload_length + 1u);
    }

    parse_result = SynaTcmDecodeMessage(
        Context->RxWire,
        SYNA_TCM_MESSAGE_HEADER_SIZE + (size_t)payload_length + 1u,
        Message);
    return parse_result == SYNA_RESULT_OK
         ? STATUS_SUCCESS : STATUS_DEVICE_PROTOCOL_ERROR;
}

/* The NX809J vendor module syna_tcm_v1_detect clocks 0x36 bytes in a
 * single SPI transfer. Extra bytes past the frame are fill, never payload.
 * A longer or malformed response falls back to the explicit IDENTIFY command. */
NTSTATUS
NxReadStartupMessage(_In_ NxDeviceContext *Context, _Out_ SynaTcmMessage *Message)
{
    const size_t burst = 54u;
    size_t frame, i;
    NTSTATUS status = NxBusRead(Context, Context->RxWire, burst);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    Context->LastHeader = ((ULONG)Context->RxWire[0] << 24) |
                          ((ULONG)Context->RxWire[1] << 16) |
                          ((ULONG)Context->RxWire[2] << 8) | Context->RxWire[3];
    for (i = 0u; i < burst; ++i) {
        if (Context->RxWire[i] == SYNA_TCM_MESSAGE_MARKER) {
            break;
        }
    }
    NxDiagValue(Context, L"NXMarkerOffset", (ULONG)i);
    frame = SYNA_TCM_MESSAGE_HEADER_SIZE + 1u + (size_t)Context->RxWire[2] +
            ((size_t)Context->RxWire[3] << 8);
    if (i != 0u || frame > burst ||
        SynaTcmDecodeMessage(Context->RxWire, frame, Message) != SYNA_RESULT_OK) {
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    return STATUS_SUCCESS;
}
