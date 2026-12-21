#pragma once
#include "model.h"

namespace cpu_thermal {
// Both values can be present in one AIDA64 snapshot, in either order.
inline void record(Sample& sample,bool diode,double value) {
    if(!good(value)||value<=0||value>150) {
        sample.aidaCpuInvalid=true;
        return;
    }
    if(diode&&sample.cpuThermometer==Sample::CpuThermometer::Cpu)return;
    sample.cpuT=value;
    sample.cpuThermometer=diode?Sample::CpuThermometer::Diode:Sample::CpuThermometer::Cpu;
}
inline const wchar_t* sourceName(const Sample* sample) {
    if(!sample)return L"等待首次采样";
    if(sample->cpuThermometer==Sample::CpuThermometer::Cpu)return L"AIDA64 · CPU (TCPU)";
    if(sample->cpuThermometer==Sample::CpuThermometer::Diode)return L"AIDA64 · CPU Diode (TCPUDIO)";
    return L"暂无有效读数";
}
}
