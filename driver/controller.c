/* SPDX-License-Identifier: GPL-2.0-only */
#include "nx_touch.h"

static NTSTATUS
NxWriteCommand(_In_ NxDeviceContext *Context, _In_ size_t Length)
{
    size_t limit = Context->Identification.max_write_size;
    size_t written;
    NTSTATUS status;

    if (limit == 0u || Length <= limit) {
        return NxBusWrite(Context, Context->TxWire, Length);
    }
    if (limit < 3u) {
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }

    status = NxBusWrite(Context, Context->TxWire, limit);
    written = limit;
    while (NT_SUCCESS(status) && written < Length) {
        size_t count = Length - written;
        if (count >= limit) {
            count = limit - 1u;
        }
        Context->IoScratch[0] = SYNA_CMD_CONTINUE_WRITE;
        RtlCopyMemory(&Context->IoScratch[1], &Context->TxWire[written], count);
        NxDelayMilliseconds(1u);
        status = NxBusWrite(Context, Context->IoScratch, count + 1u);
        written += count;
    }
    return status;
}

static NTSTATUS
NxCopyResponse(_In_ const SynaTcmMessage *Message,
               _Out_writes_bytes_to_opt_(ResponseCapacity, *ResponseLength)
                   uint8_t *Response,
               _In_ size_t ResponseCapacity,
               _Out_opt_ size_t *ResponseLength)
{
    if (ResponseLength != NULL) {
        *ResponseLength = Message->payload_length;
    }
    if (Message->payload_length == 0u || Response == NULL) {
        return STATUS_SUCCESS;
    }
    if (ResponseCapacity < Message->payload_length) {
        return STATUS_BUFFER_TOO_SMALL;
    }
    RtlCopyMemory(Response, Message->payload, Message->payload_length);
    return STATUS_SUCCESS;
}

NTSTATUS
NxIssueCommand(_In_ NxDeviceContext *Context,
               _In_ uint8_t Command,
               _In_reads_bytes_opt_(PayloadLength) const uint8_t *Payload,
               _In_ uint16_t PayloadLength,
               _Out_writes_bytes_to_opt_(ResponseCapacity, *ResponseLength)
                   uint8_t *Response,
               _In_ size_t ResponseCapacity,
               _Out_opt_ size_t *ResponseLength)
{
    size_t wire_length = 0;
    ULONGLONG started;
    NTSTATUS status;
    int result;

    if (ResponseLength != NULL) {
        *ResponseLength = 0u;
    }
    WdfWaitLockAcquire(Context->IoLock, NULL);
    result = SynaTcmBuildCommand(Command, Payload, PayloadLength,
                                 Context->TxWire, sizeof(Context->TxWire),
                                 &wire_length);
    if (result != SYNA_RESULT_OK) {
        WdfWaitLockRelease(Context->IoLock);
        return STATUS_INVALID_PARAMETER;
    }

    NxDiagValue(Context, L"NXLastCommand", Command);
    status = NxWriteCommand(Context, wire_length);
    NxDiagValue(Context, L"NXLastWriteStatus", (ULONG)status);
    if (!NT_SUCCESS(status)) {
        WdfWaitLockRelease(Context->IoLock);
        return status;
    }

    started = KeQueryInterruptTime();
    while (KeQueryInterruptTime() - started <
           NX_TOUCH_COMMAND_TIMEOUT_MS * 10000ull) {
        SynaTcmMessage message;

        NxDelayMilliseconds(10u);
        status = NxReadWireMessage(Context, &message);
        if (!NT_SUCCESS(status)) {
            continue;
        }

        if (message.code == SYNA_REPORT_IDENTIFY) {
            /* A reset also sends an ID. Never consume a late command reply
             * as the response to the next command after a reset. */
            if (Command != SYNA_CMD_IDENTIFY) {
                status = STATUS_DEVICE_NOT_READY;
                break;
            }
            if (message.payload_length < 24u) {
                continue;
            }
            status = NxCopyResponse(&message, Response, ResponseCapacity,
                                    ResponseLength);
            WdfWaitLockRelease(Context->IoLock);
            return status;
        }
        if (message.code >= SYNA_REPORT_IDENTIFY &&
            message.code != SYNA_STATUS_INVALID) {
            NxProcessMessage(Context, &message);
            continue;
        }
        if (message.code == SYNA_STATUS_IDLE ||
            message.code == SYNA_STATUS_BUSY ||
            message.code == SYNA_STATUS_PREVIOUS_COMMAND_PENDING) {
            continue;
        }
        if (message.code != SYNA_STATUS_OK) {
            status = STATUS_IO_DEVICE_ERROR;
            break;
        }

        status = NxCopyResponse(&message, Response, ResponseCapacity,
                                ResponseLength);
        WdfWaitLockRelease(Context->IoLock);
        return status;
    }

    WdfWaitLockRelease(Context->IoLock);
    KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
        "NxSynaTouch: TCM command 0x%02x failed, status %#lx\n",
        Command, NT_SUCCESS(status) ? STATUS_IO_TIMEOUT : status));
    return NT_SUCCESS(status) ? STATUS_IO_TIMEOUT : status;
}

static NTSTATUS
NxGetControllerInformation(_In_ NxDeviceContext *Context)
{
    uint8_t response[256];
    size_t response_length;
    NTSTATUS status;
    int result;
    SynaTcmMessage startup;

    if (Context->PollingMode) {
        NxDiagValue(Context, L"NXIrqAfterReset", NxPollIrqAsserted(Context));
    }
    Context->LastHeader = 0u;
    status = Context->SoftSpiActive ? NxReadStartupMessage(Context, &startup)
                                    : NxReadWireMessage(Context, &startup);
    NxDiagValue(Context, L"NXFirstHeader", Context->LastHeader);
    NxDiagValue(Context, L"NXStartupReadStatus", (ULONG)status);
    if (NT_SUCCESS(status)) { NxDiagValue(Context, L"NXStartupMessage", startup.code); }
    if (NT_SUCCESS(status) && startup.code == SYNA_REPORT_IDENTIFY &&
        startup.payload_length >= 24u) {
        result = SynaTcmParseIdentification(startup.payload,
                                            startup.payload_length,
                                            &Context->Identification);
    } else {
        if (Context->SoftSpiActive && !NT_SUCCESS(status)) {
            /* Leave the full device-tree reset interval before the first
             * command if the earlier vendor-style burst saw no valid frame. */
            NxDelayMilliseconds(120u);
        }
        status = NxIssueCommand(Context, SYNA_CMD_IDENTIFY, NULL, 0,
                                response, sizeof(response), &response_length);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        result = SynaTcmParseIdentification(response, response_length,
                                            &Context->Identification);
    }
    if (result != SYNA_RESULT_OK) {
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    NxDiagValue(Context, L"NXControllerMode", Context->Identification.mode);
    NxDiagStage(Context, 31u, STATUS_SUCCESS);
    if (Context->Identification.mode != 0x01u) {
        return STATUS_DEVICE_NOT_READY;
    }

    NxDiagStage(Context, 32u, STATUS_SUCCESS);
    /* The controller can identify in application mode before configuration is ready. */
    const ULONGLONG started = KeQueryInterruptTime();
    for (;;) {
        status = NxIssueCommand(Context, SYNA_CMD_GET_APPLICATION_INFO,
                                NULL, 0, response, sizeof(response), &response_length);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        result = SynaTcmParseApplicationInfo(response, response_length,
                                             &Context->ApplicationInfo);
        if (result != SYNA_RESULT_OK) {
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
        NxDiagValue(Context, L"NXAppStatus", Context->ApplicationInfo.status);
        switch (Context->ApplicationInfo.status) {
        case 0: /* Ready */
            NxDiagValue(Context, L"NXPanelContacts", Context->ApplicationInfo.max_objects);
            NxDiagValue(Context, L"NXRawMax",
                        ((ULONG)Context->ApplicationInfo.max_x << 16) |
                        Context->ApplicationInfo.max_y);
            return STATUS_SUCCESS;
        case 1: /* Booting */
        case 2: /* Updating */
            if (KeQueryInterruptTime() - started >= 1000ull * 10000ull) {
                return STATUS_IO_TIMEOUT;
            }
            NxDelayMilliseconds(100u);
            break;
        default:
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        }
    }
}

static NTSTATUS
NxConfigureTouchReports(_In_ NxDeviceContext *Context)
{
    uint8_t response[SYNA_TCM_MAX_CONFIG_SIZE];
    uint8_t stock[SYNA_TCM_MAX_CONFIG_SIZE];
    size_t response_length;
    size_t desired_length;
    NTSTATUS status;

    /* Confirm or install the exact format recovered from the stock module. */
    status = NxIssueCommand(Context, SYNA_CMD_GET_TOUCH_REPORT_CONFIG,
                            NULL, 0, response, sizeof(response),
                            &response_length);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (response_length == 0u) {
        return STATUS_DEVICE_PROTOCOL_ERROR;
    }
    if (response_length < SynaNx809jStockReportConfigLength ||
        RtlCompareMemory(response, SynaNx809jStockReportConfig,
                         SynaNx809jStockReportConfigLength) !=
            SynaNx809jStockReportConfigLength) {
        desired_length = Context->ApplicationInfo.max_touch_report_config_size;
        if (desired_length < SynaNx809jStockReportConfigLength ||
            desired_length > sizeof(stock)) {
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        }
        RtlZeroMemory(stock, sizeof(stock));
        RtlCopyMemory(stock, SynaNx809jStockReportConfig,
                      SynaNx809jStockReportConfigLength);
        status = NxIssueCommand(Context, SYNA_CMD_SET_TOUCH_REPORT_CONFIG,
                                stock, (uint16_t)desired_length, NULL, 0, NULL);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        status = NxIssueCommand(Context, SYNA_CMD_GET_TOUCH_REPORT_CONFIG,
                                NULL, 0, response, sizeof(response), &response_length);
        if (!NT_SUCCESS(status)) {
            return status;
        }
        if (response_length < SynaNx809jStockReportConfigLength ||
            RtlCompareMemory(response, stock, SynaNx809jStockReportConfigLength)
                != SynaNx809jStockReportConfigLength) {
            return STATUS_DEVICE_PROTOCOL_ERROR;
        }
    }
    RtlCopyMemory(Context->ReportConfig, SynaNx809jStockReportConfig,
                  SynaNx809jStockReportConfigLength);
    Context->ReportConfigLength = SynaNx809jStockReportConfigLength;
    return STATUS_SUCCESS;
}

NTSTATUS
NxControllerStart(_In_ NxDeviceContext *Context)
{
    const uint8_t touch_report_code = SYNA_REPORT_TOUCH;
    NTSTATUS status;

    Context->ControllerReady = FALSE;
    Context->ReportConfigLength = 0u;
    RtlZeroMemory(&Context->Identification, sizeof(Context->Identification));
    NxDelayMilliseconds(200u);
    NxDiagStage(Context, 20u, STATUS_SUCCESS);
    status = NxSetResetPin(Context, FALSE);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    NxDelayMilliseconds(20u);
    status = NxSetResetPin(Context, TRUE);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (Context->SoftSpiActive) {
        /* Stock syna_spi_hw_reset waits 80 ms after release. */
        NxWaitAfterReset(Context, 80u);
    } else {
        NxDelayMilliseconds(200u);
    }
    NxDiagStage(Context, 30u, STATUS_SUCCESS);
    status = NxGetControllerInformation(Context);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    NxDiagStage(Context, 40u, STATUS_SUCCESS);
    status = NxConfigureTouchReports(Context);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    NxDiagStage(Context, 50u, STATUS_SUCCESS);
    status = NxIssueCommand(Context, SYNA_CMD_ENABLE_REPORT,
                            &touch_report_code, sizeof(touch_report_code),
                            NULL, 0, NULL);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* Reporting is already enabled. A rejected rezero is nonfatal. */
    status = NxIssueCommand(Context, SYNA_CMD_REZERO, NULL, 0, NULL, 0, NULL);
    NxDiagValue(Context, L"NXRezero", (ULONG)status);
    if (status == STATUS_DEVICE_NOT_READY) {
        return status;
    }
    Context->ControllerReady = TRUE;
    return STATUS_SUCCESS;
}

void
NxControllerStop(_In_ NxDeviceContext *Context)
{
    Context->ControllerReady = FALSE;
}

void
NxProcessMessage(_In_ NxDeviceContext *Context,
                 _In_ const SynaTcmMessage *Message)
{
    SynaTouchFrame frame;
    int result;

    if (Message->code == SYNA_REPORT_IDENTIFY &&
        Message->payload_length >= 24u) {
        (void)SynaTcmParseIdentification(Message->payload,
                                         Message->payload_length,
                                         &Context->Identification);
        return;
    }
    if (!Context->ControllerReady || Message->code != SYNA_REPORT_TOUCH ||
        Context->ReportConfigLength == 0u) {
        return;
    }

    ++Context->TouchFrames;
    if (!Context->DiagFirstReport) {
        Context->DiagFirstReport = TRUE;
        NxDiagValue(Context, L"NXFirstTouchBytes", Message->payload_length);
    }
    result = SynaTcmParseTouchReport(Context->ReportConfig,
                                     Context->ReportConfigLength,
                                     Message->payload,
                                     Message->payload_length,
                                     SYNA_TCM_MAX_CONTACTS,
                                     &frame);
    if (result == SYNA_RESULT_OK) {
        NTSTATUS submit_status = NxVhfSubmitFrame(Context, &frame);
        Context->LastHidStatus = (ULONG)submit_status;
        for (unsigned int i = 0; i < SYNA_TCM_MAX_CONTACTS; ++i) {
            const SynaContact *contact = &frame.contacts[i];
            if (contact->classification == 1u || contact->classification == 2u) {
                ++Context->ContactFrames;
                Context->LastContact = (contact->x << 16) | (contact->y & 0xFFFFu);
                break;
            }
        }
        if (!Context->DiagFirstSubmit) {
            Context->DiagFirstSubmit = TRUE;
            NxDiagValue(Context, L"NXFirstHidStatus", (ULONG)submit_status);
        }
    } else {
        ++Context->ParseErrors;
        Context->LastParseError = (ULONG)(-result);
    }
}
