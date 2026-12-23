/* SPDX-License-Identifier: GPL-2.0-only */
/* Compile the production transport against a mode-0 peripheral model. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define NX809J_TOUCH_DRIVER_H
#define _In_
#define _Inout_
#define _In_reads_bytes_opt_(n)
#define _In_reads_bytes_(n)
#define _Out_writes_bytes_(n)
#define _Out_writes_bytes_opt_(n)
#define __forceinline inline
#define NT_SUCCESS(s) ((s)>=0)
#define KdPrintEx(x) ((void)0)
#define NxDiagValue(c,n,v) ((void)0)
#define TRUE 1
#define FALSE 0
#define NX809J_SE19_MINIMUM_SIZE 0x4000u
#define NX809J_PIN_PAGE_SIZE 0x1000u
#define NX_TOUCH_IO_TIMEOUT_MS 250u
#define SYNA_TCM_MAX_PAYLOAD_SIZE 4096u
#define MAXULONG UINT32_MAX
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int NTSTATUS;
typedef int BOOLEAN;
typedef struct {
    uint8_t *SeBase, *SpiPinBase;
    ULONG SeLength, GeniTxFifoDepth, GeniRxFifoDepth, GeniFifoWidthBits;
    ULONG GeniClockDivider, GeniClockSelect, GeniReady;
    ULONG SoftSpiActive, SpiPinsTouched, PollingId, PollingMode;
    ULONG ControllerReady, SpiPadsLow, SpiPadsHigh, MisoSeen, MisoBytes;
    ULONG TlmmSavedControl[4], TlmmSavedIo[4];
} NxDeviceContext;
enum { STATUS_SUCCESS=0, STATUS_IO_TIMEOUT=-1, STATUS_IO_DEVICE_ERROR=-2,
       STATUS_DEVICE_DATA_ERROR=-3, STATUS_INVALID_PARAMETER=-4,
       STATUS_DEVICE_CONFIGURATION_ERROR=-5, STATUS_DEVICE_BUSY=-6,
       STATUS_DEVICE_HARDWARE_ERROR=-7, STATUS_DEVICE_NOT_READY=-8 };
static ULONGLONG ticks;
static ULONGLONG KeQueryInterruptTime(void) { return ticks; }
static void KeStallExecutionProcessor(unsigned us) { ticks += us * 10u; }
static ULONG get(volatile ULONG *);
static void put(volatile ULONG *, ULONG);
#define READ_REGISTER_ULONG get
#define WRITE_REGISTER_ULONG put
#include "../driver/geni.c"

static ULONG se[4096], pins[4096], saved[4096];
#define CTL(n) pins[(n)*1024]
#define IO(n) pins[(n)*1024+1]
static unsigned writes, edges, samples, pulses, checking, receiving, timeout;
static int block = -1;
static uint8_t stream[4099], result[4099];
static ULONGLONG last_edge;

static ULONG get(volatile ULONG *a)
{
    if (checking && (a == &IO(1) || a == &IO(2) || a == &IO(3))) {
        return *a | ((*a >> 1) & 1u);
    }
    if (checking && a == &IO(0)) {
        assert(receiving && (IO(2)&2) && !(IO(3)&2));
        assert(edges == samples + 1 && ticks >= last_edge + 10);
        unsigned bit = samples++;
        return (stream[bit/8] >> (7-(bit%8))) & 1;
    }
    return *a;
}

static void put(volatile ULONG *a, ULONG v)
{
    /* A write to the serial engine, the input latch or any other address fails. */
    assert(a == &CTL(0) || a == &CTL(1) || a == &CTL(2) || a == &CTL(3) ||
           a == &IO(1) || a == &IO(2) || a == &IO(3));
    ++writes;
    if (block >= 0 && a == &CTL(block)) return;
    if (checking) {
        if (a == &IO(3)) {
            assert(!(IO(2)&2) && ((IO(3)^v)&2));
            if (!(v&2)) ++pulses;
            else assert(ticks >= last_edge+10);
        } else if (a == &IO(2)) {
            assert(!(IO(3)&2) && ((IO(2)^v)&2) && ticks >= last_edge+10);
            last_edge = ticks;
            if (v&2) {
                unsigned bit = edges++;
                unsigned expected = receiving ? 1u : (stream[bit/8] >> (7-(bit%8))) & 1u;
                assert(((IO(1)>>1)&1) == expected);
                if (timeout && edges==7) ticks+=3000000;
            }
        } else {
            assert(a == &IO(1) && !(IO(2)&2));
        }
    }
    *a = v;
}

int main(void)
{
    NxDeviceContext c = {0};
    c.SeBase=(uint8_t*)se;
    c.SeLength=sizeof(se);
    c.PollingId=c.PollingMode=1;
    se[0x68/4]=0x100;
    se[0x64/4]=1;
    for (unsigned i=0; i<4; i++) {
        CTL(i)=0x8084u | (i==3 ? 0x201u : 0u);
        IO(i)=i==2 ? 2 : 0;
    }
    memcpy(saved,pins,sizeof(pins));
    assert(NxGeniInitialize(&c)==STATUS_DEVICE_CONFIGURATION_ERROR);
    c.SpiPinBase=(uint8_t*)pins;
    c.PollingId=0;
    assert(NxGeniInitialize(&c)==STATUS_DEVICE_CONFIGURATION_ERROR);
    c.PollingId=1;
    se[0x40/4]=1;
    assert(NxGeniInitialize(&c)==STATUS_DEVICE_BUSY);
    se[0x40/4]=4096;
    assert(NxGeniInitialize(&c)==STATUS_DEVICE_BUSY);
    se[0x40/4]=0;
    CTL(2)=0x88;
    assert(NxGeniInitialize(&c)==STATUS_DEVICE_CONFIGURATION_ERROR);
    CTL(2)=saved[2048];
    se[0x68/4]=0;
    assert(NxGeniInitialize(&c)==STATUS_DEVICE_NOT_READY);
    se[0x68/4]=0x100;
    assert(writes==0);
    for (block=0;block<4;block++) {
        assert(NxGeniInitialize(&c)==STATUS_DEVICE_HARDWARE_ERROR);
        assert(!c.SoftSpiActive && !c.SpiPinsTouched);
        assert(!memcmp(saved,pins,sizeof(pins)));
    }
    block=-1;
    assert(NxGeniInitialize(&c)==0 && c.SoftSpiActive && !c.GeniReady);
    assert(CTL(0)==0x8080 && CTL(1)==0x8280 && CTL(2)==0x8280 && CTL(3)==0x8280);
    assert(IO(3)==2 && IO(2)==0 && IO(1)==2);
    for (unsigned i=0;i<sizeof(stream);i++) stream[i]=(uint8_t)(i*151+0xa5);
    assert(NxGeniRead(&c,result,0)==STATUS_INVALID_PARAMETER);
    assert(NxGeniWrite(&c,stream,4100)==STATUS_INVALID_PARAMETER);
    checking=1;
    unsigned lengths[]={1,3,4,27,54,64,256,4099};
    for (unsigned i=0; i<sizeof(lengths)/sizeof(lengths[0]); ++i) {
        unsigned n=lengths[i];
        for (receiving=0;receiving<2;receiving++) {
            edges=samples=pulses=0;
            if (receiving) {
                memset(result,0,sizeof(result));
                assert(NxGeniRead(&c,result,n)==0 && !memcmp(stream,result,n));
                assert(samples==8*n);
            } else assert(NxGeniWrite(&c,stream,n)==0 && !samples);
            assert(pulses==1 && edges==8*n && IO(3)==2 && IO(2)==0 && IO(1)==2);
        }
    }
    assert(c.MisoSeen==3u && c.MisoBytes==4508u);
    assert(c.SpiPadsLow==0xCu && c.SpiPadsHigh==0xEu);
    stream[0]=0;
    edges=samples=pulses=receiving=0;
    assert(NxGeniWrite(&c,stream,1)==0 && c.SpiPadsLow==0xEu);
    c.MisoSeen=c.MisoBytes=0;
    for (unsigned v=0; v<2; ++v) {
        edges=samples=pulses=0;
        receiving=1;
        stream[0]=v ? 0xFFu : 0u;
        assert(NxGeniRead(&c,result,1)==0 && c.MisoSeen==1u+v && c.MisoBytes==1u);
        c.MisoSeen=c.MisoBytes=0;
    }
    edges=samples=pulses=receiving=0;
    timeout=1;
    assert(NxGeniWrite(&c,stream,128)==STATUS_IO_TIMEOUT);
    assert(pulses==1 && edges==128 && IO(3)==2 && IO(2)==0);
    checking=0;
    NxGeniShutdown(&c);
    assert(!c.SoftSpiActive && !memcmp(saved,pins,sizeof(pins)));
    writes=0;
    NxGeniShutdown(&c);
    assert(!writes && NxGeniRead(&c,result,1)==STATUS_INVALID_PARAMETER);
    assert(NxGeniInitialize(&c)==0);
    NxGeniShutdown(&c);
    assert(!memcmp(saved,pins,sizeof(pins)));
    puts("NX809J GPIO SPI selection, pin faults, mode 0, timeout and restore: PASS");
    return 0;
}
