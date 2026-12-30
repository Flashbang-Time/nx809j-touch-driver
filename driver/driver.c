/* SPDX-License-Identifier: GPL-2.0-only */
#include "nx_touch.h"

/* Best-effort diagnostics at PASSIVE_LEVEL; never change hardware outcomes.
 * PE can read these values even when PnP reports only a generic Code 10. */
static void
NxDriverValue(_In_ WDFDRIVER Driver, _In_ PCWSTR Name, _In_ ULONG Value)
{
    WDFKEY key;
    UNICODE_STRING name;
    if (!NT_SUCCESS(WdfDriverOpenParametersRegistryKey(
            Driver, KEY_SET_VALUE,
            WDF_NO_OBJECT_ATTRIBUTES, &key))) {
        return;
    }
    RtlInitUnicodeString(&name, Name);
    (void)WdfRegistryAssignULong(key, &name, Value);
    WdfRegistryClose(key);
}

void
NxDiagValue(_In_ NxDeviceContext *Context, _In_ PCWSTR Name, _In_ ULONG Value)
{
    NxDriverValue(WdfDeviceGetDriver(Context->Device), Name, Value);
}

void
NxDiagStage(_In_ NxDeviceContext *Context, _In_ ULONG Stage, _In_ NTSTATUS Status)
{
    NxDiagValue(Context, L"NXStatus", (ULONG)Status);
    NxDiagValue(Context, L"NXStage", Stage);
}

static void
NxReadDeviceSettings(_In_ WDFDEVICE Device, _Inout_ NxDeviceContext *Context)
{
    WDFKEY key;
    UNICODE_STRING name;
    ULONG value;

    Context->GeniClockSelect = 0u;
    Context->GeniClockDivider = 2u;

    if (!NT_SUCCESS(WdfDeviceOpenRegistryKey(Device,
                                              PLUGPLAY_REGKEY_DEVICE,
                                              KEY_READ,
                                              WDF_NO_OBJECT_ATTRIBUTES,
                                              &key))) {
        return;
    }

    RtlInitUnicodeString(&name, L"PollingMode");
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &name, &value))) {
        Context->PollingMode = value == 1u;
    }
    RtlInitUnicodeString(&name, L"GeniClockSelect");
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &name, &value)) && value <= 7u) {
        Context->GeniClockSelect = value;
    }
    RtlInitUnicodeString(&name, L"GeniClockDivider");
    if (NT_SUCCESS(WdfRegistryQueryULong(key, &name, &value)) &&
        value >= 1u && value <= 0xFFFu) {
        Context->GeniClockDivider = value;
    }
    WdfRegistryClose(key);
}

/* During drvload, per-device AddReg values may not be visible in DeviceAdd.
 * The ACPI hardware ID defines the resource contract before we create
 * either a passive interrupt or the polling timer. Parse a bounded MULTI_SZ. */
static void
NxSelectHardwareMode(_In_ WDFDEVICE Device, _Inout_ NxDeviceContext *Context)
{
    WCHAR ids[512];
    ULONG bytes = 0;
    ULONG pos = 0;
    UNICODE_STRING id;
    UNICODE_STRING poll = RTL_CONSTANT_STRING(L"ACPI\\ZTE0002");
    UNICODE_STRING poll_long = RTL_CONSTANT_STRING(L"ACPI\\VEN_ZTE&DEV_0002");
    UNICODE_STRING spb = RTL_CONSTANT_STRING(L"ACPI\\ZTE0001");
    UNICODE_STRING spb_long = RTL_CONSTANT_STRING(L"ACPI\\VEN_ZTE&DEV_0001");
    NTSTATUS status = WdfDeviceQueryProperty(Device, DevicePropertyHardwareID,
                                              sizeof(ids), ids, &bytes);
    NxDiagValue(Context, L"NXHardwareIdStatus", (ULONG)status);
    if (!NT_SUCCESS(status) || bytes > sizeof(ids) || bytes % sizeof(WCHAR) != 0u) {
        return;
    }
    while (pos < bytes / sizeof(WCHAR) && ids[pos] != 0) {
        ULONG start = pos;
        while (pos < bytes / sizeof(WCHAR) && ids[pos] != 0) {
            ++pos;
        }
        if (pos == bytes / sizeof(WCHAR)) {
            return;
        }
        RtlInitUnicodeString(&id, &ids[start]);
        if (RtlEqualUnicodeString(&id, &poll, TRUE) ||
            RtlEqualUnicodeString(&id, &poll_long, TRUE)) {
            Context->PollingMode = TRUE;
            Context->PollingId = TRUE;
            return;
        }
        if (RtlEqualUnicodeString(&id, &spb, TRUE) ||
            RtlEqualUnicodeString(&id, &spb_long, TRUE)) {
            Context->PollingMode = FALSE;
            return;
        }
        ++pos;
    }
}

/* Only the WinPE package opts in. Publish a single HID collection so that
 * one tap can never be delivered as both a touch and a mouse click. */
static BOOLEAN
NxUseMouseMode(_In_ WDFDEVICE Device)
{
    WDFKEY key;
    ULONG mode = 0;
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"MouseMode");
    if (NT_SUCCESS(WdfDriverOpenParametersRegistryKey(
            WdfDeviceGetDriver(Device), KEY_QUERY_VALUE,
            WDF_NO_OBJECT_ATTRIBUTES, &key))) {
        NTSTATUS status = WdfRegistryQueryULong(key, &name, &mode);
        WdfRegistryClose(key);
        return NT_SUCCESS(status) && mode == 1u;
    }
    return FALSE;
}

static NTSTATUS
NxCreateDeviceObjects(_In_ WDFDEVICE Device, _Inout_ NxDeviceContext *Context)
{
    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_INTERRUPT_CONFIG interrupt_config;
    WDF_TIMER_CONFIG timer_config;
    NTSTATUS status;

    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    attributes.ParentObject = Device;

    status = WdfWaitLockCreate(&attributes, &Context->IoLock);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = WdfIoTargetCreate(Device, &attributes, &Context->SpbTarget);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    if (Context->PollingMode) {
        WDF_TIMER_CONFIG_INIT(&timer_config, NxEvtPollTimer);
        timer_config.AutomaticSerialization = FALSE;
        attributes.ExecutionLevel = WdfExecutionLevelPassive;
        return WdfTimerCreate(&timer_config, &attributes, &Context->PollTimer);
    }
    status = WdfIoTargetCreate(Device, &attributes, &Context->ResetTarget);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_INTERRUPT_CONFIG_INIT(&interrupt_config, NxEvtInterruptIsr, NULL);
    interrupt_config.PassiveHandling = TRUE;
    return WdfInterruptCreate(Device, &interrupt_config,
                              WDF_NO_OBJECT_ATTRIBUTES, &Context->Interrupt);
}

static void
NxUnmapRegisters(_Inout_ NxDeviceContext *Context)
{
    if (Context->SpiPinBase != NULL) {
        MmUnmapIoSpace(Context->SpiPinBase, NX809J_SPI_PIN_SIZE);
        Context->SpiPinBase = NULL;
    }
    if (Context->IrqPinBase != NULL) {
        MmUnmapIoSpace(Context->IrqPinBase, NX809J_PIN_PAGE_SIZE);
        Context->IrqPinBase = NULL;
    }
    if (Context->ResetPinBase != NULL) {
        MmUnmapIoSpace(Context->ResetPinBase, NX809J_PIN_PAGE_SIZE);
        Context->ResetPinBase = NULL;
    }
    if (Context->WrapperBase != NULL) {
        MmUnmapIoSpace(Context->WrapperBase, Context->WrapperLength);
        Context->WrapperBase = NULL;
    }
    if (Context->SeBase != NULL) {
        MmUnmapIoSpace(Context->SeBase, Context->SeLength);
        Context->SeBase = NULL;
    }
}

static void
NxCloseHardware(_Inout_ NxDeviceContext *Context)
{
    NxControllerStop(Context);
    NxRestorePollingPins(Context);
    NxVhfDelete(Context);
    if (Context->ResetTargetOpen) {
        WdfIoTargetClose(Context->ResetTarget);
        Context->ResetTargetOpen = FALSE;
    }
    if (Context->SpbTargetOpen) {
        WdfIoTargetClose(Context->SpbTarget);
        Context->SpbTargetOpen = FALSE;
    }
    if (Context->BusBackend == NxBusBackendGeniMmio) {
        NxGeniShutdown(Context);
    }
    Context->BusBackend = NxBusBackendNone;
    NxUnmapRegisters(Context);
}

NTSTATUS
DriverEntry(_In_ PDRIVER_OBJECT DriverObject,
            _In_ PUNICODE_STRING RegistryPath)
{
    WDF_DRIVER_CONFIG config;
    WDFDRIVER driver;
    NTSTATUS status;

    WDF_DRIVER_CONFIG_INIT(&config, NxEvtDeviceAdd);
    status = WdfDriverCreate(DriverObject, RegistryPath,
                             WDF_NO_OBJECT_ATTRIBUTES, &config, &driver);
    if (NT_SUCCESS(status)) {
        NxDriverValue(driver, L"NXEntry", 8u);
    }
    return status;
}

NTSTATUS
NxEvtDeviceAdd(_In_ WDFDRIVER Driver, _Inout_ PWDFDEVICE_INIT DeviceInit)
{
    WDF_PNPPOWER_EVENT_CALLBACKS pnp_callbacks;
    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_DEVICE_POWER_POLICY_IDLE_SETTINGS idle_settings;
    NxDeviceContext *context;
    WDFDEVICE device;
    NTSTATUS status;

    NxDriverValue(Driver, L"NXAdd", 1u);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnp_callbacks);
    pnp_callbacks.EvtDevicePrepareHardware = NxEvtDevicePrepareHardware;
    pnp_callbacks.EvtDeviceReleaseHardware = NxEvtDeviceReleaseHardware;
    pnp_callbacks.EvtDeviceD0Entry = NxEvtDeviceD0Entry;
    pnp_callbacks.EvtDeviceD0Exit = NxEvtDeviceD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnp_callbacks);
    WdfDeviceInitSetDeviceType(DeviceInit, FILE_DEVICE_UNKNOWN);
    WdfDeviceInitSetIoType(DeviceInit, WdfDeviceIoBuffered);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, NxDeviceContext);
    status = WdfDeviceCreate(&DeviceInit, &attributes, &device);
    if (!NT_SUCCESS(status)) {
        NxDriverValue(Driver, L"NXStatus", (ULONG)status);
        return status;
    }

    context = NxGetDeviceContext(device);
    RtlZeroMemory(context, sizeof(*context));
    context->Device = device;
    NxReadDeviceSettings(device, context);
    NxSelectHardwareMode(device, context);
    context->MouseMode = context->PollingId && NxUseMouseMode(device);
    NxDiagValue(context, L"NXMouseMode", context->MouseMode);
    NxDiagValue(context, L"NXDiagnosticVersion", 8u);
    NxDiagValue(context, L"NXPollingMode", context->PollingMode);
    NxDiagStage(context, 1u, STATUS_SUCCESS);

    /* There is no Windows clock/rail provider for SE19 yet: stay in D0. */
    WDF_DEVICE_POWER_POLICY_IDLE_SETTINGS_INIT(&idle_settings,
                                                IdleCannotWakeFromS0);
    idle_settings.Enabled = WdfFalse;
    status = WdfDeviceAssignS0IdleSettings(device, &idle_settings);
    if (!NT_SUCCESS(status)) {
        NxDiagStage(context, 1u, status);
        return status;
    }

    status = NxCreateDeviceObjects(device, context);
    NxDiagStage(context, 2u, status);
    return status;
}

NTSTATUS
NxEvtDevicePrepareHardware(_In_ WDFDEVICE Device,
                           _In_ WDFCMRESLIST ResourcesRaw,
                           _In_ WDFCMRESLIST ResourcesTranslated)
{
    NxDeviceContext *context = NxGetDeviceContext(Device);
    ULONG count;
    ULONG index;
    NTSTATUS status;
    PHYSICAL_ADDRESS reset_pin = { 0 };
    PHYSICAL_ADDRESS irq_pin = { 0 };
    PHYSICAL_ADDRESS spi_pins = { 0 };

    UNREFERENCED_PARAMETER(ResourcesRaw);

    context->HasSpbConnection = FALSE;
    context->HasResetConnection = FALSE;
    context->SeLength = 0u;
    context->WrapperLength = 0u;
    count = WdfCmResourceListGetCount(ResourcesTranslated);
    for (index = 0; index < count; ++index) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR descriptor =
            WdfCmResourceListGetDescriptor(ResourcesTranslated, index);

        if (descriptor == NULL) {
            continue;
        }
        if (descriptor->Type == CmResourceTypeMemory) {
            ULONGLONG start =
                (ULONGLONG)descriptor->u.Memory.Start.QuadPart;
            if (start == NX809J_SE19_PHYSICAL_BASE &&
                descriptor->u.Memory.Length >= NX809J_SE19_MINIMUM_SIZE) {
                context->SePhysicalAddress = descriptor->u.Memory.Start;
                context->SeLength = descriptor->u.Memory.Length;
            } else if (start == NX809J_QUP4_PHYSICAL_BASE &&
                       descriptor->u.Memory.Length >=
                           NX809J_QUP4_MINIMUM_SIZE) {
                context->WrapperPhysicalAddress = descriptor->u.Memory.Start;
                context->WrapperLength = descriptor->u.Memory.Length;
            } else if (context->PollingId && start == NX809J_SPI_PIN_BASE &&
                       descriptor->u.Memory.Length == NX809J_SPI_PIN_SIZE &&
                       descriptor->ShareDisposition != CmResourceShareShared &&
                       (descriptor->Flags & CM_RESOURCE_MEMORY_READ_ONLY) == 0u) {
                spi_pins = descriptor->u.Memory.Start;
            } else if (context->PollingMode &&
                       descriptor->u.Memory.Length == NX809J_PIN_PAGE_SIZE) {
                if (start == NX809J_RESET_PIN_BASE) {
                    reset_pin = descriptor->u.Memory.Start;
                } else if (start == NX809J_IRQ_PIN_BASE) {
                    irq_pin = descriptor->u.Memory.Start;
                }
            }
            continue;
        }
        if (descriptor->Type == CmResourceTypeConnection) {
            UCHAR connection_class = descriptor->u.Connection.Class;
            UCHAR connection_type = descriptor->u.Connection.Type;

            if (connection_class == CM_RESOURCE_CONNECTION_CLASS_SERIAL &&
                connection_type == CM_RESOURCE_CONNECTION_TYPE_SERIAL_SPI &&
                !context->HasSpbConnection) {
                context->SpbConnectionId.LowPart =
                    descriptor->u.Connection.IdLowPart;
                context->SpbConnectionId.HighPart =
                    descriptor->u.Connection.IdHighPart;
                context->HasSpbConnection = TRUE;
            } else if (connection_class == CM_RESOURCE_CONNECTION_CLASS_GPIO &&
                       connection_type == CM_RESOURCE_CONNECTION_TYPE_GPIO_IO &&
                       !context->HasResetConnection) {
                context->ResetConnectionId.LowPart =
                    descriptor->u.Connection.IdLowPart;
                context->ResetConnectionId.HighPart =
                    descriptor->u.Connection.IdHighPart;
                context->HasResetConnection = TRUE;
            }
        }
    }

    NxDiagValue(context, L"NXSeLength", context->SeLength);
    NxDiagValue(context, L"NXWrapperLength", context->WrapperLength);
    NxDiagValue(context, L"NXSoftMap", spi_pins.QuadPart ? 1u : 0u);
    NxDiagValue(context, L"NXPins", (reset_pin.QuadPart ? 1u : 0u) |
                                   (irq_pin.QuadPart ? 2u : 0u));
    NxDiagStage(context, 3u, STATUS_DEVICE_CONFIGURATION_ERROR);
    if (context->PollingMode) {
        if (reset_pin.QuadPart == 0 || irq_pin.QuadPart == 0 || context->SeLength == 0u) {
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        }
    } else if (!context->HasResetConnection ||
               (context->SeLength == 0u && !context->HasSpbConnection)) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }

    if (context->SeLength != 0u) {
        context->SeBase = (PUCHAR)MmMapIoSpaceEx(
            context->SePhysicalAddress, context->SeLength,
            PAGE_READWRITE | PAGE_NOCACHE);
        if (context->SeBase == NULL) {
            NxDiagStage(context, 3u, STATUS_INSUFFICIENT_RESOURCES);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
        if (context->WrapperLength != 0u) {
            context->WrapperBase = (PUCHAR)MmMapIoSpaceEx(
                context->WrapperPhysicalAddress, context->WrapperLength,
                PAGE_READWRITE | PAGE_NOCACHE);
            if (context->WrapperBase == NULL) {
                NxDiagStage(context, 3u, STATUS_INSUFFICIENT_RESOURCES);
                NxUnmapRegisters(context);
                return STATUS_INSUFFICIENT_RESOURCES;
            }
        }
        context->BusBackend = NxBusBackendGeniMmio;
    } else {
        context->BusBackend = NxBusBackendSpb;
        status = NxOpenResourceTarget(context->SpbTarget,
                                      context->SpbConnectionId);
        if (!NT_SUCCESS(status)) {
            context->BusBackend = NxBusBackendNone;
            NxDiagStage(context, 3u, status);
            return status;
        }
        context->SpbTargetOpen = TRUE;
    }

    if (context->PollingMode) {
        if (spi_pins.QuadPart != 0) {
            context->SpiPinBase = (PUCHAR)MmMapIoSpaceEx(
                spi_pins, NX809J_SPI_PIN_SIZE, PAGE_READWRITE | PAGE_NOCACHE);
            if (context->SpiPinBase == NULL) {
                NxDiagStage(context, 3u, STATUS_INSUFFICIENT_RESOURCES);
                NxCloseHardware(context);
                return STATUS_INSUFFICIENT_RESOURCES;
            }
            NxDiagValue(context, L"NXSoftMap", 2u);
        }
        context->ResetPinBase = (PUCHAR)MmMapIoSpaceEx(reset_pin, NX809J_PIN_PAGE_SIZE,
                                                      PAGE_READWRITE | PAGE_NOCACHE);
        context->IrqPinBase = (PUCHAR)MmMapIoSpaceEx(irq_pin, NX809J_PIN_PAGE_SIZE,
                                                    PAGE_READWRITE | PAGE_NOCACHE);
        if (context->ResetPinBase == NULL || context->IrqPinBase == NULL) {
            NxDiagStage(context, 3u, STATUS_INSUFFICIENT_RESOURCES);
            NxCloseHardware(context);
            return STATUS_INSUFFICIENT_RESOURCES;
        }
    } else {
        status = NxOpenResourceTarget(context->ResetTarget, context->ResetConnectionId);
        if (!NT_SUCCESS(status)) {
            NxDiagStage(context, 3u, status);
            NxCloseHardware(context);
            return status;
        }
        context->ResetTargetOpen = TRUE;
    }

    NxDiagStage(context, 4u, STATUS_SUCCESS);
    status = NxVhfCreate(context);
    NxDiagStage(context, 5u, status);
    if (!NT_SUCCESS(status)) {
        NxCloseHardware(context);
    }
    return status;
}

NTSTATUS
NxEvtDeviceReleaseHardware(_In_ WDFDEVICE Device,
                           _In_ WDFCMRESLIST ResourcesTranslated)
{
    NxDeviceContext *context = NxGetDeviceContext(Device);

    UNREFERENCED_PARAMETER(ResourcesTranslated);
    NxCloseHardware(context);
    return STATUS_SUCCESS;
}

NTSTATUS
NxEvtDeviceD0Entry(_In_ WDFDEVICE Device,
                   _In_ WDF_POWER_DEVICE_STATE PreviousState)
{
    NxDeviceContext *context = NxGetDeviceContext(Device);
    NTSTATUS status;

    UNREFERENCED_PARAMETER(PreviousState);
    if (context->BusBackend == NxBusBackendGeniMmio) {
        NxDiagStage(context, 10u, STATUS_SUCCESS);
        status = NxGeniInitialize(context);
        NxDiagStage(context, 11u, status);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }
    if (context->PollingMode) {
        NxDiagStage(context, 12u, STATUS_SUCCESS);
        status = NxConfigurePollingPins(context);
    } else {
        status = STATUS_SUCCESS;
    }
    if (NT_SUCCESS(status)) {
        status = NxControllerStart(context);
    }
    if (context->SoftSpiActive) {
        /* Commit the measurements outside of all reset and transfer timing. */
        NxDiagValue(context, L"NXRstLow", context->ResetLowIo);
        NxDiagValue(context, L"NXRstHigh", context->ResetHighIo);
        NxDiagValue(context, L"NXIrqSeen", context->IrqSeen);
        NxDiagValue(context, L"NXIdleMiso", context->MisoIdle);
        NxDiagValue(context, L"NXRxLevels", context->MisoSeen);
        NxDiagValue(context, L"NXRxBytes", context->MisoBytes);
        NxDiagValue(context, L"NXPadLow", context->SpiPadsLow);
        NxDiagValue(context, L"NXPadHigh", context->SpiPadsHigh);
    }
    if (!NT_SUCCESS(status)) {
        NxDiagValue(context, L"NXStatus", (ULONG)status);
        NxDiagValue(context, L"NXHeader", context->LastHeader);
        NxRestorePollingPins(context);
    }
    context->Powered = NT_SUCCESS(status);
    if (!NT_SUCCESS(status)) {
        KdPrintEx((DPFLTR_IHVDRIVER_ID, DPFLTR_ERROR_LEVEL,
            "NxSynaTouch: controller start failed, status %#lx\n", status));
    }
    if (!NT_SUCCESS(status) && context->BusBackend == NxBusBackendGeniMmio) {
        NxGeniShutdown(context);
    }
    if (context->Powered && context->PollingMode) {
        WdfTimerStart(context->PollTimer, WDF_REL_TIMEOUT_IN_MS(NX_TOUCH_POLL_MS));
    }
    if (NT_SUCCESS(status)) { NxDiagStage(context, 100u, status); }
    return status;
}

NTSTATUS
NxEvtDeviceD0Exit(_In_ WDFDEVICE Device,
                  _In_ WDF_POWER_DEVICE_STATE TargetState)
{
    NxDeviceContext *context = NxGetDeviceContext(Device);

    UNREFERENCED_PARAMETER(TargetState);
    if (context->PollingMode) {
        WdfWaitLockAcquire(context->IoLock, NULL);
    }
    context->Powered = FALSE;
    if (context->PollingMode) {
        WdfWaitLockRelease(context->IoLock);
        WdfTimerStop(context->PollTimer, TRUE);
    }
    NxControllerStop(context);
    NxRestorePollingPins(context);
    (void)NxVhfSubmitRelease(context);
    if (context->BusBackend == NxBusBackendGeniMmio) {
        NxGeniShutdown(context);
    }
    return STATUS_SUCCESS;
}

BOOLEAN
NxEvtInterruptIsr(_In_ WDFINTERRUPT Interrupt, _In_ ULONG MessageId)
{
    WDFDEVICE device = WdfInterruptGetDevice(Interrupt);
    NxDeviceContext *context = NxGetDeviceContext(device);
    SynaTcmMessage message;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(MessageId);
    if (!context->Powered || !context->ControllerReady) {
        return FALSE;
    }

    /* Drain the report while the passive GPIO interrupt is masked. */
    WdfWaitLockAcquire(context->IoLock, NULL);
    status = NxReadWireMessage(context, &message);
    if (NT_SUCCESS(status)) {
        NxProcessMessage(context, &message);
    }
    WdfWaitLockRelease(context->IoLock);
    return TRUE;
}

VOID
NxEvtPollTimer(_In_ WDFTIMER Timer)
{
    WDFDEVICE device = (WDFDEVICE)WdfTimerGetParentObject(Timer);
    NxDeviceContext *context = NxGetDeviceContext(device);
    ULONG delay = NX_TOUCH_POLL_MS;
    ULONG i;

    WdfWaitLockAcquire(context->IoLock, NULL);
    if (context->Powered && context->ControllerReady) {
        ++context->Polls;
        /* Retry before reading a new frame, even when lift cleared the IRQ. */
        if (context->RetryTouch) {
            context->LastHidStatus = (ULONG)NxVhfRetryTouch(context);
            if (context->RetryTouch) {
                /* Back off but allow newer controller state to supersede
                 * a repeatedly rejected report rather than stall SPI. */
                delay = 40u;
            }
        }
        for (i = 0; i < 4u && NxPollIrqAsserted(context); ++i) {
            SynaTcmMessage message;
            NTSTATUS status;
            ++context->IrqReads;
            status = NxReadWireMessage(context, &message);
            if (!NT_SUCCESS(status)) {
                ++context->BusErrors;
                context->LastBusError = (ULONG)status;
                delay = 80u;
                break;
            }
            NxProcessMessage(context, &message);
            if (context->RetryTouch) { break; }
        }
        /* Never write the registry per finger, interrupt or SPI transaction. */
        if (KeQueryInterruptTime() >= context->NextSnapshot) {
            context->NextSnapshot = KeQueryInterruptTime() + 20000000ull;
            NxDiagValue(context, L"NXPolls", context->Polls);
            NxDiagValue(context, L"NXIrqReads", context->IrqReads);
            NxDiagValue(context, L"NXHeader", context->LastHeader);
            NxDiagValue(context, L"NXBusErrors", context->BusErrors);
            NxDiagValue(context, L"NXBusError", context->LastBusError);
            NxDiagValue(context, L"NXFrames", context->TouchFrames);
            NxDiagValue(context, L"NXParseErrors", context->ParseErrors);
            NxDiagValue(context, L"NXParseError", context->LastParseError);
            NxDiagValue(context, L"NXContacts", context->ContactFrames);
            NxDiagValue(context, L"NXLastXY", context->LastContact);
            NxDiagValue(context, L"NXHidXY", context->LastHidXY);
            NxDiagValue(context, L"NXActive", context->MouseMode ?
                        context->Pointer.pressed : context->LastTouchReport.contact_count);
            NxDiagValue(context, L"NXPeakTips", context->PeakTips);
            NxDiagValue(context, L"NXTouchSubmits", context->TouchSubmits);
            NxDiagValue(context, L"NXTouchFailures", context->TouchFailures);
            NxDiagValue(context, L"NXTouchRetries", context->TouchRetries);
            NxDiagValue(context, L"NXReleases", context->Releases);
            NxDiagValue(context, L"NXFeatures", (ULONG)context->FeatureReads);
            if (context->DiagFirstSubmit) {
                NxDiagValue(context, L"NXHid", context->LastHidStatus);
            }
        }
        WdfTimerStart(Timer, WDF_REL_TIMEOUT_IN_MS(delay));
    }
    WdfWaitLockRelease(context->IoLock);
}
