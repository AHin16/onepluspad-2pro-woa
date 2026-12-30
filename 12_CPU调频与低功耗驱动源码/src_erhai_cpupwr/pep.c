#include "cpupower.h"

static LONG FindCore(PCUNICODE_STRING id) {
    static const PCWSTR names[]={L"\\_SB.CPU",L"\\_SB_.CPU",L"ACPI\\QUALCOMM_-_ARMV8_(64-BIT)_FAMILY_8_MODEL_1_REVISION_404\\"};
    if(!id || !id->Buffer)return -1;
    for(ULONG i=0;i<RTL_NUMBER_OF(names);i++) {
        UNICODE_STRING prefix;RtlInitUnicodeString(&prefix,names[i]);
        if(id->Length==prefix.Length+sizeof(WCHAR) && RtlPrefixUnicodeString(&prefix,id,TRUE)) {
            WCHAR number=id->Buffer[prefix.Length/sizeof(WCHAR)];
            if(number>=L'0' && number<=L'7')return (LONG)(number-L'0');
        }
    }
    return -1;
}
static SM_CORE *CoreHandle(PEPHANDLE handle) {
    ULONG_PTR offset=(ULONG_PTR)handle-(ULONG_PTR)Sm.Core;
    return offset<sizeof(Sm.Core) && offset%sizeof(SM_CORE)==0?(SM_CORE*)handle:NULL;
}

BOOLEAN SmDeviceNotification(ULONG notification,PVOID data) {
    LONG core;
    switch(notification) {
    case PEP_DPM_PREPARE_DEVICE:case PEP_DPM_ABANDON_DEVICE: {
        PPEP_PREPARE_DEVICE prepare=data;
        core=FindCore(prepare->DeviceId);
        prepare->DeviceAccepted=(core>=0);
        return TRUE;
    }
    case PEP_DPM_REGISTER_DEVICE: {
        PPEP_REGISTER_DEVICE registration=data;
        core=FindCore(registration->DeviceId);
        if(core<0) {
            registration->DeviceHandle=NULL;
            registration->DeviceAccepted=PepDeviceNotAccepted;
            return TRUE;
        }
        registration->DeviceHandle=(PEPHANDLE)&Sm.Core[core];
        registration->DeviceAccepted=PepDeviceAccepted;
        InterlockedOr(&Sm.RegisteredMask,1<<core);
        if(Sm.RegisteredMask==255)KeSetEvent(&Sm.Wake,0,FALSE);
        return TRUE;
    }
    case PEP_DPM_UNREGISTER_DEVICE: {
        PPEP_UNREGISTER_DEVICE registration=data;
        SM_CORE *item=CoreHandle(registration->DeviceHandle);
        if(item)InterlockedAnd(&Sm.RegisteredMask,~(1<<item->Number));
        return TRUE;
    }
    case PEP_DPM_DEVICE_POWER_STATE: {
        PPEP_DEVICE_POWER_STATE power=data;
        if(!CoreHandle(power->DeviceHandle))return FALSE;
        power->Complete=TRUE;return TRUE;
    }
    case PEP_DPM_NOTIFY_COMPONENT_IDLE_STATE: {
        PPEP_NOTIFY_COMPONENT_IDLE_STATE state=data;
        if(state->IdleState!=0)return FALSE;
        state->Completed=TRUE;return TRUE;
    }
    case PEP_DPM_WORK: {
        PPEP_WORK work=data;
        work->WorkInformation=NULL;work->NeedWork=FALSE;
        return TRUE;
    }
    case PEP_DPM_POWER_CONTROL_REQUEST: {
        PPEP_POWER_CONTROL_REQUEST request=data;
        request->Status=STATUS_NOT_SUPPORTED;request->BytesReturned=0;
        return TRUE;
    }
    case PEP_DPM_DEVICE_STARTED:
    case PEP_DPM_SYSTEM_LATENCY_UPDATE:
    case PEP_DPM_POWER_CONTROL_COMPLETE:return TRUE;
    default:return FALSE;
    }
}

BOOLEAN SmProcessorNotification(PEPHANDLE handle,ULONG notification,PVOID data) {
    SM_CORE *core=CoreHandle(handle);ULONG domain,index,i;
    if(notification==PEP_NOTIFY_PPM_QUERY_PLATFORM_STATES) {
        if(!data)return FALSE;
        ((PPEP_PPM_QUERY_PLATFORM_STATES)data)->PlatformStateCount=0;
        return TRUE;
    }
    if(notification==PEP_NOTIFY_PPM_PERF_CHECK_COMPLETE) {
        return TRUE;
    }
    if(notification==PEP_NOTIFY_PPM_QUERY_DOMAIN_INFO) {
        PPEP_PPM_QUERY_DOMAIN_INFO information=data;
        if(!information || information->DomainId>=2)return FALSE;
        information->CoordinationType=PROCESSOR_DOMAIN_COORDINATION_SW_ANY;
        information->IdleProcessorsDiscounted=TRUE;
        information->SchedulerDirectedTransitionsSupported=FALSE;
        information->AffinitizePerfSet=FALSE;
        /* 对齐 SCMI FastChannel 真实调频延迟 (1ms / 200us)，提升 PPM 调频响应度 */
        information->WorstCaseTransitionLatency=10000;
        information->WorstCaseTransitionOverhead=2000;
        return TRUE;
    }
    if(!core)return FALSE;
    domain=SmDomain(core->Number);
    switch(notification) {
    case PEP_NOTIFY_PPM_QUERY_CAPABILITIES: {
        PPEP_PPM_QUERY_CAPABILITIES capabilities=data;
        RtlZeroMemory(capabilities,sizeof(*capabilities));
        capabilities->FeedbackCounterCount=2;
        capabilities->IdleStateCount=3;
        capabilities->PerformanceStatesSupported=TRUE;
        capabilities->DiscretePerformanceStateCount=SM_LEVEL_COUNT;
        return TRUE;
    }
    case PEP_NOTIFY_PPM_QUERY_FEEDBACK_COUNTERS: {
        PPEP_PPM_QUERY_FEEDBACK_COUNTERS counters=data;
        if(counters->Count!=2)return FALSE;
        RtlZeroMemory(counters->Counters,2*sizeof(counters->Counters[0]));
        for(i=0;i<2;i++) {
            counters->Counters[i].Type=PROCESSOR_FEEDBACK_TYPE_INSTANTANEOUS;
            counters->Counters[i].Counter=i;
            counters->Counters[i].NominalRate=i?SmFrequencyKhz[domain][SM_LEVEL_COUNT-1]:(SmFrequencyKhz[domain][SM_LEVEL_COUNT-1]+500)/1000;
        }
        return TRUE;
    }
    case PEP_NOTIFY_PPM_FEEDBACK_READ: {
        PPEP_PPM_FEEDBACK_READ read=data;
        if(read->CounterIndex>=2)return FALSE;
        ULONG level=SmCurrentRealLevel(domain);
        ULONG khz=SmFrequencyKhz[domain][level];
        read->InstantaneousValue=read->CounterIndex?khz:(khz+500)/1000;
        return TRUE;
    }
    case PEP_NOTIFY_PPM_QUERY_PERF_CAPABILITIES: {
        PPEP_PPM_QUERY_PERF_CAPABILITIES capabilities=data;
        capabilities->HighestPerformance=SmFrequencyKhz[domain][SM_LEVEL_COUNT-1];
        capabilities->NominalPerformance=capabilities->HighestPerformance;
        capabilities->LowestNonlinearPerformance=SmFrequencyKhz[domain][0];
        capabilities->LowestPerformance=capabilities->LowestNonlinearPerformance;
        capabilities->DomainId=domain;capabilities->DomainMembers=domain?2:6;
        return TRUE;
    }
    case PEP_NOTIFY_PPM_QUERY_DISCRETE_PERF_STATES: {
        PPEP_PPM_QUERY_DISCRETE_PERF_STATES states=data;
        if(states->Count!=SM_LEVEL_COUNT || !states->States)return FALSE;
        RtlZeroMemory(states->States,states->Count*sizeof(states->States[0]));
        for(i=0;i<states->Count;i++) {
            index=SmLevelFromState(i);
            states->States[i].Performance=SmFrequencyKhz[domain][index];
            states->States[i].Frequency=(SmFrequencyKhz[domain][index]+500)/1000;
        }
        return TRUE;
    }
    case PEP_NOTIFY_PPM_PERF_CONSTRAINTS: {
        PPEP_PPM_PERF_CONSTRAINTS constraints=data;
        /* 解锁满血 4.32 GHz 上报，不再被 CPUCP sustained_freq (4060 MHz) 人工截断 */
        constraints->GuaranteedPerformanceLimit=SmFrequencyKhz[domain][SmEffectiveCeiling(domain)];
        constraints->LimitReasons=Sm.Fault?PERFORMANCE_LIMIT_POWER:
            (Sm.ThermalLimit[domain]<SM_LEVEL_COUNT-1)?PERFORMANCE_LIMIT_THERMAL:0;
        return TRUE;
    }
    case PEP_NOTIFY_PPM_PERF_SET: {
        PPEP_PPM_PERF_SET request=data;
        index=SmChooseLevel(domain,request->DesiredPerformance,request->MaximumPerformance);
        SmRequestLevel(domain,index);return TRUE;
    }
    case PEP_NOTIFY_PPM_PERF_SET_STATE: {
        PPEP_PPM_PERF_SET_STATE request=data;
        if(request->DesiredPerformanceState==PEP_SET_STATE_AUTONOMOUS_MODE)return FALSE;
        index=SmChooseState(request->DesiredPerformanceState,
                            request->MinimumPerformanceState,request->MaximumPerformanceState);
        if(index==MAXULONG)return FALSE;
        SmRequestLevel(domain,index);return TRUE;
    }
    case PEP_NOTIFY_PPM_QUERY_PERF_EPP_SUPPORT:
        ((PPEP_PPM_QUERY_PERF_EPP_SUPPORT)data)->EnergyPerformancePreferenceSupported=FALSE;
        return TRUE;
    case PEP_NOTIFY_PPM_QUERY_AUTONOMOUS_SUPPORT:
        ((PPEP_PPM_QUERY_PERF_AUTONOMOUS_SUPPORT)data)->AutonomousCapability=PROCESSOR_AUTONOMOUS_CAPABILITY_UNSUPPORTED;
        return TRUE;
    case PEP_NOTIFY_PPM_QUERY_IDLE_STATES_V2: {
        PPEP_PPM_QUERY_IDLE_STATES_V2 states=data;
        if(states->Count!=3)return FALSE;
        PPEP_PROCESSOR_IDLE_STATE_V2 list=states->IdleStates;
        RtlZeroMemory(list,3*sizeof(list[0]));
        for(i=0;i<3;i++) {
            list[i].Interruptible=TRUE;
            list[i].CacheCoherent=TRUE;
            list[i].ThreadContextRetained=TRUE;
            list[i].WakesSpuriously=TRUE;
        }
        /* State 0: 浅层 WFI (1us)
           State 1: 单核 PSCI Retention 0x00000004 (小核 222/560us, 大核 302/686us)
           State 2: 集群 PSCI Deep Idle cl5 0x01000054 (入口+退出 4133us, 最小驻留 9144us, OSI 模式) */
        list[0].Latency=10;
        list[0].BreakEvenDuration=10;
        list[1].Latency=domain?3020:2220;
        list[1].BreakEvenDuration=domain?6860:5600;
        list[2].Latency=41330;
        list[2].BreakEvenDuration=91440;
        return TRUE;
    }
    case PEP_NOTIFY_PPM_TEST_IDLE_STATE: {
        PPEP_PPM_TEST_IDLE_STATE state=data;
        if(state->PlatformState!=PEP_PLATFORM_IDLE_STATE_NONE || state->ProcessorState>=3) {
            state->VetoReason=1;
            return TRUE;
        }
        if(state->ProcessorState==0) {
            state->VetoReason=0;
            return TRUE;
        }
        LONG maxLv=InterlockedCompareExchange(&Sm.IdleMaxLevel,0,0);
        BOOLEAN baseReady=(InterlockedCompareExchange(&Sm.Retention,0,0)!=0) &&
                          (InterlockedCompareExchange(&Sm.RegisteredMask,0,0)==255) &&
                          (InterlockedCompareExchange(&Sm.UpIdleMask,0,0)==255) &&
                          !InterlockedCompareExchange(&Sm.Stopping,0,0);
        if(state->ProcessorState==1) {
            state->VetoReason=(baseReady && maxLv>=1)?0:1;
        } else {
            /* State 2 (cl5 0x01000054): 需 OSI 模式已启用且未因 INVALID_PARAMETERS 禁用 */
            BOOLEAN allowCl5=baseReady && maxLv>=2 && Sm.PsciOsiEnabled &&
                             !InterlockedCompareExchange(&Sm.Cl5Disabled,0,0);
            state->VetoReason=allowCl5?0:1;
        }
        return TRUE;
    }
    case PEP_NOTIFY_PPM_IDLE_COMPLETE:
        return TRUE;
    case PEP_NOTIFY_PPM_IDLE_PRE_EXECUTE:
    case PEP_NOTIFY_PPM_IDLE_EXECUTE: {
        PPEP_PPM_IDLE_EXECUTE state=data;
        if(state->ProcessorState>=3 || state->PlatformState!=PEP_PLATFORM_IDLE_STATE_NONE ||
           KeGetCurrentProcessorNumber()!=core->Number){state->Status=STATUS_INVALID_PARAMETER;return TRUE;}
        state->Status=STATUS_SUCCESS;
        if(notification==PEP_NOTIFY_PPM_IDLE_PRE_EXECUTE)return TRUE;
        __dsb(_ARM64_BARRIER_SY);
        LONG bit=(1L<<core->Number);
        if(!(InterlockedCompareExchange(&Sm.UpIdleMask,0,0)&bit)) {
            InterlockedOr(&Sm.UpIdleMask,bit);
        }
        LONG maxLv=InterlockedCompareExchange(&Sm.IdleMaxLevel,0,0);
        if(!state->ProcessorState || !InterlockedCompareExchange(&Sm.Retention,0,0) ||
           maxLv<=0 || InterlockedCompareExchange(&Sm.UpIdleMask,0,0)!=255 ||
           InterlockedCompareExchange(&Sm.Stopping,0,0)) {
            InterlockedIncrement64(&Sm.IdleEntries[0]);
            __wfi();
            return TRUE;
        }
        LONG mask=InterlockedOr(&Sm.IdleCoreMask,bit)|bit;
        ULONG clusterMask=domain?0xC0u:0x3Fu;
        ULONG lv=1,psciState=SM_PSCI_STATE_RET;
        if(state->ProcessorState>=2 && maxLv>=2 && Sm.PsciOsiEnabled &&
           !InterlockedCompareExchange(&Sm.Cl5Disabled,0,0) &&
           ((ULONG)mask&clusterMask)==clusterMask) {
            if(maxLv>=3 && Sm.LlccIslandOk && (mask&0xFF)==0xFF) {
                lv=3;psciState=SM_PSCI_STATE_SS3;
            } else {
                lv=2;psciState=SM_PSCI_STATE_CL5;
            }
        }
        LONG rc=SmPsci(SM_CPU_SUSPEND,psciState);
        if(lv>1 && rc<0) {
            if(rc==-3) {
                InterlockedIncrement(&Sm.IdleDenied[lv]);
            } else {
                InterlockedIncrement(&Sm.IdleRejected[lv]);
                /* 仅在固件明确返回 INVALID_PARAMETERS (-2) 时禁用该级 */
                if(rc==-2 && lv==2)InterlockedExchange(&Sm.Cl5Disabled,1);
            }
            lv=1;
            rc=SmPsci(SM_CPU_SUSPEND,SM_PSCI_STATE_RET);
        }
        if(rc<0) {
            InterlockedIncrement(&Sm.IdleRejected[1]);
            if(rc==-2 || InterlockedIncrement(&Sm.RetFailStreak)>=16) {
                InterlockedExchange(&Sm.Retention,0);
            }
            InterlockedIncrement64(&Sm.IdleEntries[0]);
            __wfi();
        } else {
            InterlockedExchange(&Sm.RetFailStreak,0);
            InterlockedIncrement64(&Sm.IdleEntries[lv]);
        }
        SmGicrWakeCore(core->Number);
        InterlockedAnd(&Sm.IdleCoreMask,~bit);
        return TRUE;
    }
    default:return FALSE;
    }
}
