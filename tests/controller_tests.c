/* SPDX-License-Identifier: GPL-2.0-only */
/* Compile the real controller state machine with a scripted TouchComm bus. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "syna_hid.h"

#define NX809J_TOUCH_DRIVER_H
#define _In_
#define _In_reads_bytes_opt_(n)
#define _Out_writes_bytes_to_opt_(n,m)
#define _Out_opt_
#define NX_TOUCH_COMMAND_TIMEOUT_MS 2000u
#define TRUE 1
#define FALSE 0
#define NT_SUCCESS(s) ((s) >= 0)
#define KdPrintEx(x) ((void)0)
#define WdfWaitLockAcquire(a,b) assert(!locked++)
#define WdfWaitLockRelease(a) assert(!--locked)
#define RtlCopyMemory memcpy
#define RtlZeroMemory(p,n) memset(p,0,n)
#define RtlCompareMemory(a,b,n) (memcmp(a,b,n) == 0 ? (n) : 0u)
#define NxDiagValue(c,n,v) ((void)0)
#define NxDiagStage(c,n,v) ((void)0)
#define NxSetResetPin(c,v) (STATUS_SUCCESS)
typedef int NTSTATUS;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
enum { STATUS_SUCCESS=0, STATUS_IO_TIMEOUT=-1, STATUS_DEVICE_PROTOCOL_ERROR=-2,
       STATUS_BUFFER_TOO_SMALL=-3, STATUS_DEVICE_CONFIGURATION_ERROR=-4,
       STATUS_DEVICE_NOT_READY=-5, STATUS_IO_DEVICE_ERROR=-6, STATUS_INVALID_PARAMETER=-7 };
typedef struct {
    uint8_t TxWire[4099], IoScratch[4099], ReportConfig[256];
    size_t ReportConfigLength;
    SynaIdentification Identification;
    SynaApplicationInfo ApplicationInfo;
    int ControllerReady, DiagFirstReport, DiagFirstSubmit, PollingMode, SoftSpiActive;
    ULONG LastHeader;
    ULONG LastHidStatus, TouchFrames, ParseErrors, ContactFrames, LastContact, LastParseError;
} NxDeviceContext;
static int locked, writes, reads;
static ULONGLONG ticks;
static ULONGLONG KeQueryInterruptTime(void) { return ticks; }
static void NxDelayMilliseconds(unsigned ms) { ticks += ms * 10000ull; }
static uint8_t commands[32];
static SynaTcmMessage replies[32];
static int count;
static void queue(uint8_t code, const uint8_t *payload, uint16_t len)
{
    assert(count < 32);
    replies[count++] = (SynaTcmMessage){code, payload, len, 0};
}
static NTSTATUS NxBusWrite(NxDeviceContext *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
    assert(locked && n > 0 && writes < 32);
    commands[writes++] = p[0];
    return 0;
}
static NTSTATUS NxReadWireMessage(NxDeviceContext *ctx, SynaTcmMessage *out)
{
    (void)ctx;
    if (reads == count) return STATUS_IO_TIMEOUT;
    *out = replies[reads++];
    return 0;
}
static NTSTATUS NxVhfSubmitFrame(NxDeviceContext *ctx, const SynaTouchFrame *frame)
{
    (void)ctx;
    NxHidTouchReport report;
    SynaHidBuildTouchReport(frame, 1215, 2687, &report);
    assert(report.contact_count == 1);
    return 0;
}
void NxProcessMessage(NxDeviceContext *, const SynaTcmMessage *);
static unsigned startup_reads;
static NTSTATUS NxReadStartupMessage(NxDeviceContext *ctx, SynaTcmMessage *out)
{
    ++startup_reads;
    return NxReadWireMessage(ctx, out);
}
static void NxWaitAfterReset(NxDeviceContext *ctx, ULONG ms)
{
    assert(ctx->SoftSpiActive && ms == 80);
    NxDelayMilliseconds(ms);
}
#include "../driver/controller.c"

int main(void)
{
    NxDeviceContext ctx = {0};
    uint8_t id[24] = {1,1}, app[38] = {0}, touch[24] = {0};
    uint8_t wrong[2] = {7,8};
    app[12] = 32;
    queue(SYNA_REPORT_IDENTIFY, id, 3); /* truncated at power-on */
    queue(SYNA_STATUS_BUSY, NULL, 0);
    queue(SYNA_REPORT_IDENTIFY, id, sizeof(id));
    queue(SYNA_STATUS_OK, app, sizeof(app));
    queue(SYNA_STATUS_OK, SynaNx809jStockReportConfig, SynaNx809jStockReportConfigLength);
    queue(SYNA_STATUS_OK, NULL, 0);
    queue(SYNA_STATUS_NOT_IMPLEMENTED, NULL, 0); /* optional rezero */
    ctx.SoftSpiActive = 1;
    assert(NxControllerStart(&ctx) == 0 && ctx.ControllerReady && !locked && startup_reads == 1);
    assert(writes == 5 && commands[0] == SYNA_CMD_IDENTIFY && commands[3] == SYNA_CMD_ENABLE_REPORT);
    touch[15] = 1; touch[16] = 0x11; touch[17] = 11; touch[19] = 15;
    SynaTcmMessage m = {SYNA_REPORT_TOUCH, touch, sizeof(touch), 0};
    NxProcessMessage(&ctx, &m);
    assert(ctx.ContactFrames == 1 && ctx.LastContact == 0x000B000Fu && ctx.DiagFirstSubmit);
    --m.payload_length;
    NxProcessMessage(&ctx, &m);
    assert(ctx.ContactFrames == 1 && ctx.ParseErrors == 1);
    NxControllerStop(&ctx);

    writes = 0;
    assert(NxConfigureTouchReports(&ctx) == STATUS_IO_TIMEOUT && writes == 1 && !locked);
    writes = 0;
    queue(SYNA_STATUS_OK, wrong, sizeof(wrong));
    queue(SYNA_STATUS_OK, NULL, 0);
    queue(SYNA_STATUS_OK, wrong, sizeof(wrong));
    assert(NxConfigureTouchReports(&ctx) == STATUS_DEVICE_PROTOCOL_ERROR);
    assert(writes == 3 && commands[1] == SYNA_CMD_SET_TOUCH_REPORT_CONFIG && !locked);
    queue(SYNA_REPORT_IDENTIFY, id, sizeof(id));
    assert(NxConfigureTouchReports(&ctx) == STATUS_DEVICE_NOT_READY && !locked);
    puts("NX809J controller state machine: PASS");
    return 0;
}
