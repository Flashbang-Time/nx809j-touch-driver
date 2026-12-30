/* SPDX-License-Identifier: GPL-2.0-only */
/* Compile the production VHF path against a synchronous test sink. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "syna_hid.h"
#define NX809J_TOUCH_DRIVER_H
#ifndef _In_
#define _In_
#define _In_opt_
#endif
#define C_ASSERT(x) _Static_assert(x,#x)
#define TRUE 1
#define FALSE 0
#define NT_SUCCESS(s) ((s)>=0)
#define STATUS_INVALID_DEVICE_REQUEST -2
#define STATUS_DEVICE_NOT_READY -3
#define STATUS_SUCCESS 0
#define UNREFERENCED_PARAMETER(x) (void)(x)
#define RtlZeroMemory(p,n) memset(p,0,n)
#define InterlockedIncrement(p) (++*(p))
typedef int NTSTATUS;
typedef void VOID;
typedef void *PVOID,*VHFOPERATIONHANDLE;
typedef uint32_t ULONG;
typedef uint16_t USHORT;
typedef uint8_t UCHAR,*PUCHAR;
typedef struct { PUCHAR reportBuffer; ULONG reportBufferLen; UCHAR reportId; } HID_XFER_PACKET,*PHID_XFER_PACKET;
typedef struct {
    void *VhfHandle;
    int MouseMode,RetryTouch,PollingMode;
    ULONG Releases,LastHidXY,PeakTips,TouchFailures,TouchSubmits,TouchRetries,FeatureReads;
    SynaPointerState Pointer;
    SynaApplicationInfo ApplicationInfo;
    NxHidTouchReport PendingTouch,LastTouchReport;
} NxDeviceContext;
typedef void (*FeatureFn)(PVOID,VHFOPERATIONHANDLE,PVOID,PHID_XFER_PACKET);
typedef struct {
    PVOID VhfClientContext;
    unsigned VendorID,ProductID,VersionNumber;
    FeatureFn EvtVhfAsyncOperationGetFeature;
} VHF_CONFIG;
#define VHF_CONFIG_INIT(c,d,n,p) do { memset(c,0,sizeof(*(c)));assert((n)>0 && (p)!=NULL); } while(0)
static VHF_CONFIG saved;
static int featureStatus,fail;
static NxHidTouchReport wire;
static int VhfCreate(VHF_CONFIG *c,void **v){ saved=*c; *v=&saved; return 0; }
#define VhfStart(h) 0
#define VhfDelete(h,x) ((void)0)
#define VhfAsyncOperationComplete(h,s) ((void)(h),featureStatus=(s))
static uint64_t KeQueryInterruptTime(void){static uint64_t t=65534000;return t+=1000;}
static int VhfReadReportSubmit(void *h,HID_XFER_PACKET *p){
    assert(h==&saved && p->reportId==1 && p->reportBufferLen==64);
    memcpy(&wire,p->reportBuffer,64);
    return fail?-1:0;
}
void NxEvtVhfGetFeature(PVOID,VHFOPERATIONHANDLE,PVOID,PHID_XFER_PACKET);
NTSTATUS NxVhfRetryTouch(NxDeviceContext *);
#include "../driver/hid.c"

static void contacts(NxDeviceContext *ctx,unsigned mask){
    uint8_t payload[96]={0};
    SynaTouchFrame frame;
    for(int id=9;id>=0;--id)if(mask&(1u<<id)){
        unsigned pos=16+8*payload[15]++;
        payload[pos]=(uint8_t)(0x10+id);
        payload[pos+1]=(uint8_t)(100+id);
        payload[pos+3]=(uint8_t)(200+id);
    }
    assert(!SynaTcmParseTouchReport(SynaNx809jStockReportConfig,
        SynaNx809jStockReportConfigLength,payload,16+8*payload[15],10,&frame));
    assert(NxVhfSubmitFrame(ctx,&frame)==(fail?-1:0));
}
int main(void){
    NxDeviceContext c={0};
    uint8_t data[2]={0};
    HID_XFER_PACKET f={data,2,2};
    c.PollingMode=1;
    assert(!NxVhfCreate(&c) && saved.ProductID==0x8091);
    saved.EvtVhfAsyncOperationGetFeature(&c,NULL,NULL,&f);
    assert(!featureStatus && data[0]==2 && data[1]==10);
    contacts(&c,1023);
    assert(wire.contact_count==10 && c.PeakTips==10 && wire.scan_time==65535);
    contacts(&c,0x155);
    assert(wire.contact_count==10 && c.Releases==5 && wire.scan_time==0);
    unsigned ids=0;
    for(int i=0;i<10;i++){
        NxHidContact p=wire.contacts[i];
        assert(p.contact_id<10 && p.x==100+p.contact_id && p.y==200+p.contact_id);
        assert(p.flags==((p.contact_id&1)?2:3));
        ids|=1u<<p.contact_id;
    }
    assert(ids==1023);
    contacts(&c,1023);
    assert(wire.contact_count==10 && c.Releases==5);
    fail=1;
    contacts(&c,0);
    assert(c.RetryTouch && c.LastTouchReport.contact_count==10 && c.Releases==5);
    fail=0;
    assert(!NxVhfRetryTouch(&c) && wire.contact_count==10);
    for(int i=0;i<10;i++)assert(wire.contacts[i].flags==2);
    assert(!c.RetryTouch && c.Releases==15 && !c.LastTouchReport.contact_count);
    assert(c.TouchFailures==1 && c.TouchRetries==1 && c.TouchSubmits==4);
    contacts(&c,0);
    assert(!wire.contact_count && c.Releases==15);
    NxVhfDelete(&c);
    puts("Ten contacts, partial lifts, ID reuse, scan wrap and VHF retry: PASS");
    return 0;
}
