//
//  sens_cpu.cpp
//  SensorsCPU
//
//  Based on code by mercurysquad, superhai © 2008
//  Based on code from Open Hardware Monitor project by Michael Möller © 2011
//  Based on code by slice © 2013
//  Portions copyright © 2010 Natan Zalkin <natan.zalkin@me.com>.
//  Copyright © 2018 vit9696. All rights reserved.
//

#include <VirtualSMCSDK/kern_vsmcapi.hpp>
#include <Headers/kern_time.hpp>
#include <Headers/kern_devinfo.hpp>
#include <Headers/kern_version.hpp>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOTimerEventSource.h>

extern "C" {
#include <i386/pmCPU.h>
}


#include "SMCProcessor.hpp"
#include "KeyImplementations.hpp"

OSDefineMetaClassAndStructors(SMCProcessor, IOService)

bool ADDPR(debugEnabled) = false;
uint32_t ADDPR(debugPrintDelay) = 0;

void SMCProcessor::readTjmax() {
	uint32_t cpu = cpu_number();
	if (cpu < CPUInfo::MaxCpus && cpuTopology.numberToLogical[cpu] == 0) {
		uint64_t tjmax;
		if (readMsr(MSR_TEMPERATURE_TARGET, tjmax)) {
			counters.tjmax[cpuTopology.numberToPackage[cpu]] =
				static_cast<uint8_t>(getBitField<uint64_t>(tjmax, 23, 16));
		} else {
			// All Nehalem+ processors support MSR_TEMPERATURE_TARGET, but let's have a failsafe value.
			counters.tjmax[cpuTopology.numberToPackage[cpu]] = 100;
		}
	}
}

void SMCProcessor::readRapl() {
	uint32_t cpu = cpu_number();
	if (cpu < CPUInfo::MaxCpus && cpuTopology.numberToLogical[cpu] == 0) {
		auto pkg = cpuTopology.numberToPackage[cpu];
		uint64_t msr;
		if (readMsr(MSR_RAPL_POWER_UNIT, msr)) {
			// auto powerUnits = static_cast<uint8_t>(getBitField<uint64_t>(msr, 3, 0));
			auto energyUnits = static_cast<uint8_t>(getBitField<uint64_t>(msr, 12, 8));
			// auto timeUnits = static_cast<uint8_t>(getBitField<uint64_t>(msr, 19, 16));

			if (energyUnits > 0) {
				// e.g. 0xA0E03 -> 0.00025
				counters.energyUnits[pkg] = 1.0 / getBit<uint32_t>(energyUnits);
			}
		}

	}
}

bool SMCProcessor::bindCurrentThreadToCpu(uint32_t cpu)
{
	// Obtain power management callbacks
	pmCallBacks_t callbacks {};
	pmKextRegister(PM_DISPATCH_VERSION, nullptr, &callbacks);

	if (!callbacks.LCPUtoProcessor) {
		SYSLOG("scpu", "failed to obtain LCPUtoProcessor");
		return false;
	}

	if (!callbacks.ThreadBind) {
		SYSLOG("scpu", "failed to obtain ThreadBind");
		return false;
	}

	auto preemptionLock = IOSimpleLockAlloc();
	if (!preemptionLock) {
		SYSLOG("scpu", "Preemption lock cannot be allocated");
		return false;
	}

	IOSimpleLockLock(preemptionLock);

	bool success = true;
	auto enable = ml_set_interrupts_enabled(FALSE);
	auto processor = callbacks.LCPUtoProcessor(cpu);
	if (processor != nullptr) {
		callbacks.ThreadBind(processor);
	} else {
		SYSLOG("scpu", "failed to call LCPUtoProcessor with cpu %u", cpu);
		success = false;
	}

	IOSimpleLockUnlock(preemptionLock);
	ml_set_interrupts_enabled(enable);

	IOSimpleLockFree(preemptionLock);

	return success;
}

void SMCProcessor::staticThreadEntry(thread_call_param_t param0, thread_call_param_t param1)
{
	auto *that = OSDynamicCast(SMCProcessor, reinterpret_cast<OSObject*>(param0));
	if (!that) {
		SYSLOG("scpu", "Failed to get pointer to SMIMonitor");
		return;
	}

	uint32_t cpu = static_cast<uint32_t>(reinterpret_cast<uint64_t>(param1));
	// This should not happen
	if (cpu >= CPUInfo::MaxCpus) {
		SYSLOG("scpu", "CPU number cannot exceed %zu", CPUInfo::MaxCpus);
		return;
	}

	DBGLOG("scpu", "staticThreadEntry for CPU number %u is started", cpu);

	if (!that->bindCurrentThreadToCpu(cpu))
		return;
#ifdef DEBUG
	auto enable = ml_set_interrupts_enabled(FALSE);
	assert(cpu_number() == cpu);
	ml_set_interrupts_enabled(enable);
#endif

	while (true) {
		IOSleep(TimerTimeoutMs);
		that->updateCounters(cpu);
	}
}

void SMCProcessor::updateCounters(uint32_t cpu) {
	// This should not happen
	if (cpu >= CPUInfo::MaxCpus)
		return;

	// Ignore hyper-threaded cores
	auto package = cpuTopology.numberToPackage[cpu];
	auto logical = cpuTopology.numberToLogical[cpu];
	if (logical >= cpuTopology.physicalCount[package])
		return;

	uint64_t msr = 0;

	// Temperature per core
	if (counters.eventFlags & Counters::ThermalCore) {
		auto physical = cpuTopology.numberToPhysicalUnique(cpu);
		if ((msr = rdmsr64(MSR_IA32_THERM_STATUS)) & 0x80000000) {
			counters.thermalStatus[physical] =
				getBitField<uint32_t>(static_cast<uint32_t>(msr), 22, 16);
		}
	}

	if (logical == 0) {
		// Temperature per package
		if ((counters.eventFlags & Counters::ThermalPackage) &&
			((msr = rdmsr64(MSR_IA32_PACKAGE_THERM_STATUS)) & 0x80000000)) {
			counters.thermalStatusPackage[package] =
				getBitField<uint32_t>(static_cast<uint32_t>(msr), 22, 16);
		}

		// Energy counters
		for (size_t i = 0; i < Counters::EnergyTotal; i++) {
			if (counters.eventFlags & Counters::energyFlags(i)) {
				msr = rdmsr64(Counters::energyMsrs(i));
				counters.energyAfter[package][i] = msr;
				if (counters.energyBefore[package][i] == 0)
					counters.energyBefore[package][i] = msr;
			}
		}

		// Voltage support
		if (counters.eventFlags & Counters::Voltage) {
			counters.voltage[package] = getBitField<uint64_t>(rdmsr64(MSR_PERF_STATUS), 47, 32) /
				static_cast<float>(getBit(13));
		}
	}
}

void SMCProcessor::refreshCoreTemperatures() {
	struct Snapshot {
		SMCProcessor *processor;
		DtsSample byCpu[CPUInfo::MaxCpus] {};
	} snapshot {this};

	mp_rendezvous_no_intrs([](void *arg) {
		auto &snapshot = *static_cast<Snapshot *>(arg);
		const auto &topology = snapshot.processor->cpuTopology;
		const auto cpu = static_cast<uint32_t>(cpu_number());
		if (cpu >= CPUInfo::MaxCpus || topology.numberToPackage[cpu] != 0 ||
			topology.numberToLogical[cpu] >= topology.physicalCount[0])
			return;

		uint64_t status;
		if (readMsr(MSR_IA32_THERM_STATUS, status))
			snapshot.byCpu[cpu] = decodeDtsStatus(status);
	}, &snapshot);

	IOSimpleLockLock(counterLock);
	bzero(coreTemperatures, sizeof(coreTemperatures));
	for (size_t cpu = 0; cpu < CPUInfo::MaxCpus; ++cpu) {
		if (snapshot.byCpu[cpu].valid && cpuTopology.numberToPhysical[cpu] < cpuTopology.physicalCount[0])
			coreTemperatures[cpuTopology.numberToPhysical[cpu]] = snapshot.byCpu[cpu];
	}
	coreRefreshTime = getCurrentTimeNs();
	coreRefreshPending = false;
	IOSimpleLockUnlock(counterLock);
}

bool SMCProcessor::readCoreTemperature(size_t package, size_t core, int16_t &temperature) {
	IOSimpleLockLock(counterLock);
	const auto age = getCurrentTimeNs() - coreRefreshTime;
	const bool refresh = age >= CoreRefreshIntervalNs && !coreRefreshPending;
	if (refresh)
		coreRefreshPending = true;

	const auto sample = coreTemperatures[core];
	const auto tjmax = counters.tjmax[package];
	IOSimpleLockUnlock(counterLock);

	if (refresh)
		thread_call_enter(coreRefreshCall);
	if (!sample.valid || age >= CoreSampleLifetimeNs)
		return false;
	temperature = tjmax - sample.distance;
	return true;
}

bool SMCProcessor::readPackageTemperature(size_t package, int16_t &temperature) {
	uint64_t status;
	if (!readMsr(MSR_IA32_PACKAGE_THERM_STATUS, status))
		return false;
	const auto sample = decodeDtsStatus(status);
	if (!sample.valid)
		return false;
	temperature = counters.tjmax[package] - sample.distance;
	return true;
}

void SMCProcessor::releaseSamplingResources() {
	// Startup can fail before any sampling calls are submitted.
	for (auto &call : threadHandles) {
		if (call)
			thread_call_free(call);
		call = nullptr;
	}
	if (coreRefreshCall) {
		thread_call_free(coreRefreshCall);
		coreRefreshCall = nullptr;
	}
	if (workloop && timerEventSource)
		workloop->removeEventSource(timerEventSource);
	OSSafeReleaseNULL(timerEventSource);
	OSSafeReleaseNULL(workloop);
	if (counterLock) {
		IOSimpleLockFree(counterLock);
		counterLock = nullptr;
	}
}

void SMCProcessor::timerCallback() {
	IOSimpleLockLock(counterLock);
	if (counters.eventFlags) {
		auto time = getCurrentTimeNs();
		auto timerDelta = time - timerEventLastTime;
		auto energyDelta = time - timerEnergyLastTime;

		timerEventLastTime = time;

		// Recalculate real energy values after time
		if (energyDelta >= MinDeltaForRescheduleNs && (counters.eventFlags & Counters::PowerAny)) {
			timerEnergyLastTime = time;
			for (size_t i = 0; i < cpuTopology.packageCount; i++) {
				for (size_t j = 0; j < Counters::EnergyTotal; j++) {
					double p;
					if (counters.energyAfter[i][j] < counters.energyBefore[i][j])
						p = UINT64_MAX - counters.energyBefore[i][j] + counters.energyAfter[i][j];
					else
						p = counters.energyAfter[i][j] - counters.energyBefore[i][j];

					counters.energyBefore[i][j] = counters.energyAfter[i][j];
					counters.power[i][j] = p / (energyDelta / 1000000000.0) * counters.energyUnits[i];
				}
			}
		}

		// timerEventSource->setTimeoutMS calls thread_call_enter_delayed_with_leeway, which spins.
		// If the previous one was too long ago, schedule another one for differential recalculation!
		if (timerDelta > MaxDeltaForRescheduleNs)
			timerEventScheduled = timerEventSource->setTimeoutMS(TimerTimeoutMs) == kIOReturnSuccess;
		else
			timerEventScheduled = false;
	}

	IOSimpleLockUnlock(counterLock);
}

void SMCProcessor::setupKeys(size_t coreOffset) {
	uint32_t val = 0;

	// MSR_IA32_THERM_STATUS Digital Readout (RO) supported If CPUID.06H:EAX[0] = 1
	if (CPUInfo::getCpuid(6, 0, &val) && (val & getBit<uint32_t>(0)))
		counters.eventFlags |= Counters::ThermalCore;

	// MSR_IA32_PACKAGE_THERM_STATUS supported If CPUID.06H: EAX[6] = 1
	// Bit 06: PTM. Package thermal management is supported if set.
	if (CPUInfo::getCpuid(6, 0, &val) && (val & getBit<uint32_t>(6)))
		counters.eventFlags |= Counters::ThermalPackage;

	// Great Intel has no way to determine whether RAPL is available, so all the projects
	// hardcode it based on cpu identification. Assume it will not be removed in the future.
	if (cpuGeneration >= CPUInfo::CpuGeneration::SandyBridge && !portableThermalOnly) {
		mp_rendezvous_no_intrs([](void *cpu) {
			static_cast<SMCProcessor *>(cpu)->readRapl();
		}, this);

		if (counters.energyUnits[0] > 0) {
			// Linux kernel checks the availability of RAPL msrs by reading them and comparing to zero.
			// Assume they are available on any core and cpu package if at all.
			uint64_t msr;
			if (readMsr(MSR_PKG_ENERGY_STATUS, msr))
				counters.eventFlags |= Counters::PowerTotal;
			if (readMsr(MSR_PP0_ENERGY_STATUS, msr))
				counters.eventFlags |= Counters::PowerCores;
			if (readMsr(MSR_PP1_ENERGY_STATUS, msr))
				counters.eventFlags |= Counters::PowerUncore;
			if (readMsr(MSR_DRAM_ENERGY_STATUS, msr))
				counters.eventFlags |= Counters::PowerDram;
		}

		// Also called MSR_IA32_PERF_STS, but the format we rely on refers to MSR_PERF_STATUS.
		uint64_t msr;
		if (readMsr(MSR_PERF_STATUS, msr))
			counters.eventFlags |= Counters::Voltage;
	}

	DBGLOG("scpu", "resulting event flags: %u, total cores: %u, total pkg: %u", counters.eventFlags, cpuTopology.totalPhysical(), cpuTopology.packageCount);

	// The following key additions are to be sorted!
	uint8_t core = 0, pkg = 0, coreInPkg = 0;
	uint8_t maxCores = min(cpuTopology.totalPhysical(), MaxIndexCount);

	if (counters.eventFlags & Counters::PowerCores) {
		VirtualSMCAPI::addKey(KeyPC0C, vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp96, new CpEnergyKey(this, Counters::EnergyCoresIdx)));
		VirtualSMCAPI::addKey(KeyPC0R, vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp96, new CpEnergyKey(this, Counters::EnergyCoresIdx)));
		VirtualSMCAPI::addKey(KeyPCAM, vsmcPlugin.data, VirtualSMCAPI::valueWithFlt(0, new CpEnergyKey(this, Counters::EnergyCoresIdx)));
		VirtualSMCAPI::addKey(KeyPCPC, vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp96, new CpEnergyKey(this, Counters::EnergyCoresIdx)));
	}

	if (counters.eventFlags & Counters::PowerUncore) {
		VirtualSMCAPI::addKey(KeyPC0G, vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp96, new CpEnergyKey(this, Counters::EnergyUncoreIdx)));
		VirtualSMCAPI::addKey(KeyPCGC, vsmcPlugin.data, VirtualSMCAPI::valueWithFlt(0, new CpEnergyKey(this, Counters::EnergyUncoreIdx)));
		VirtualSMCAPI::addKey(KeyPCGM, vsmcPlugin.data, VirtualSMCAPI::valueWithFlt(0, new CpEnergyKey(this, Counters::EnergyUncoreIdx)));
		VirtualSMCAPI::addKey(KeyPCPG, vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp96, new CpEnergyKey(this, Counters::EnergyUncoreIdx)));
	}

	if (counters.eventFlags & Counters::PowerDram) {
		VirtualSMCAPI::addKey(KeyPC3C, vsmcPlugin.data, VirtualSMCAPI::valueWithFlt(0, new CpEnergyKey(this, Counters::EnergyDramIdx)));
		VirtualSMCAPI::addKey(KeyPCEC, vsmcPlugin.data, VirtualSMCAPI::valueWithFlt(0, new CpEnergyKey(this, Counters::EnergyDramIdx)));
	}

	if (counters.eventFlags & Counters::PowerTotal) {
		VirtualSMCAPI::addKey(KeyPCPR, vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp96, new CpEnergyKey(this, Counters::EnergyTotalIdx)));
		VirtualSMCAPI::addKey(KeyPCPT, vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp96, new CpEnergyKey(this, Counters::EnergyTotalIdx)));
		VirtualSMCAPI::addKey(KeyPCTR, vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp96, new CpEnergyKey(this, Counters::EnergyTotalIdx)));
	}

	//TODO: we report exact same temperature to all keys (raw and filtered) and do zero error correction.
	// We also are unaware of fractional part of the temperature reported like in Intel Power Gadget.
	while (core < maxCores) {
		// Unlike real Macs our keys are not writable!
		if (counters.eventFlags & Counters::ThermalCore) {
			VirtualSMCAPI::addKey(KeyTC0C(coreOffset + core), vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78, new TempCore(this, pkg, core)));
			VirtualSMCAPI::addKey(KeyTC0c(coreOffset + core), vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78, new TempCore(this, pkg, core)));
		}

		core++;
		coreInPkg++;
		if (coreInPkg >= cpuTopology.physicalCount[pkg]) {
			coreInPkg = 0;
			pkg++;
		}
	}

	for (pkg = 0; pkg < cpuTopology.packageCount; pkg++) {
		if (counters.eventFlags & Counters::ThermalPackage) {
			VirtualSMCAPI::addKey(KeyTC0D(pkg), vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78, new TempPackage(this, pkg)));
			VirtualSMCAPI::addKey(KeyTC0E(pkg), vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78, new TempPackage(this, pkg)));
			VirtualSMCAPI::addKey(KeyTC0F(pkg), vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78, new TempPackage(this, pkg)));
			VirtualSMCAPI::addKey(KeyTC0G(pkg), vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78));
			VirtualSMCAPI::addKey(KeyTC0H(pkg), vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78, new TempPackage(this, pkg)));
			VirtualSMCAPI::addKey(KeyTC0J(pkg), vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78));
			VirtualSMCAPI::addKey(KeyTC0P(pkg), vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78, new TempPackage(this, pkg)));
			VirtualSMCAPI::addKey(KeyTC0p(pkg), vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp78, new TempPackage(this, pkg)));
		}

		if (counters.eventFlags & Counters::Voltage)
			VirtualSMCAPI::addKey(KeyVC0C(pkg), vsmcPlugin.data, VirtualSMCAPI::valueWithSp(0, SmcKeyTypeSp3c, new VoltagePackage(this, pkg)));
	}
	qsort(const_cast<VirtualSMCKeyValue *>(vsmcPlugin.data.data()), vsmcPlugin.data.size(), sizeof(VirtualSMCKeyValue), VirtualSMCKeyValue::compare);
}

IOService *SMCProcessor::probe(IOService *provider, SInt32 *score) {
	provider->setProperty("SMCProcessorStartStatus", "probe");
	if (getKernelVersion() < KernelVersion::Lion) {
		DBGLOG("scpu", "unsupported before 10.7");
		return nullptr;
	}

	return IOService::probe(provider, score);
}

bool SMCProcessor::start(IOService *provider) {
	provider->setProperty("SMCProcessorStartStatus", "start");
	DBGLOG("scpu", "starting up cpu sensors");

	if (!IOService::start(provider)) {
		provider->setProperty("SMCProcessorStartStatus", "parent-start-failed");
		SYSLOG("scpu", "failed to start the parent");
		return false;
	}

	setProperty("VersionInfo", kextVersion);

	auto &bdi = BaseDeviceInfo::get();
	cpuGeneration = bdi.cpuGeneration;
	cpuFamily = bdi.cpuFamily;
	cpuModel = bdi.cpuModel;
	cpuStepping = bdi.cpuStepping;
	uint32_t thermalFeatures = 0;
	const bool hasThermalLeaf = CPUInfo::getCpuid(6, 0, &thermalFeatures);
	portableThermalOnly = hasThermalLeaf && raptorLakePThermal(
		bdi.cpuVendor == CPUInfo::CpuVendor::Intel, cpuFamily, cpuModel, thermalFeatures);
	provider->setProperty("SMCProcessorDetectedCpuGeneration", static_cast<uint32_t>(cpuGeneration), 32);
	provider->setProperty("SMCProcessorThermalOnly", portableThermalOnly);
	// Keep Lilu's shared identity and the kernel's CPUID emulation unchanged.
	// The local fallback admits only this physical Intel model with both DTS bits.
	if (cpuGeneration == CPUInfo::CpuGeneration::Unknown && portableThermalOnly)
		cpuGeneration = CPUInfo::CpuGeneration::RaptorLake;
	provider->setProperty("SMCProcessorCpuGeneration", static_cast<uint32_t>(cpuGeneration), 32);
	provider->setProperty("SMCProcessorCpuFamily", cpuFamily, 32);
	provider->setProperty("SMCProcessorCpuModel", cpuModel, 32);
	if (cpuGeneration == CPUInfo::CpuGeneration::Unknown ||
		cpuGeneration < CPUInfo::CpuGeneration::Penryn) {
		provider->setProperty("SMCProcessorStartStatus", "unsupported-generation");
		SYSLOG("scpu", "failed to find a compatible processor");
		return false;
	}

	DBGLOG("scpu", "obtained generation %d %X:%X:%X", cpuGeneration, cpuFamily, cpuModel, cpuStepping);

	if (!CPUInfo::getCpuTopology(cpuTopology)) {
		provider->setProperty("SMCProcessorStartStatus", "topology-failed");
		SYSLOG("scpu", "failed to get cpu topology");
		return false;
	}

	thermalOnDemand = portableThermalOnly && cpuTopology.packageCount == 1;
	bool success = false;
	counterLock = IOSimpleLockAlloc();
	if (counterLock && thermalOnDemand) {
		coreRefreshCall = thread_call_allocate_with_priority([](thread_call_param_t self, thread_call_param_t) {
			static_cast<SMCProcessor *>(self)->refreshCoreTemperatures();
		}, this, THREAD_CALL_PRIORITY_KERNEL);
		success = coreRefreshCall != nullptr;
	} else if (counterLock) {
		workloop = IOWorkLoop::workLoop();
		timerEventSource = IOTimerEventSource::timerEventSource(this, [](OSObject *object, IOTimerEventSource *) {
			auto cp = OSDynamicCast(SMCProcessor, object);
			if (cp) cp->timerCallback();
		});
		success = workloop && timerEventSource && workloop->addEventSource(timerEventSource) == kIOReturnSuccess;
	}
	if (!success) {
		provider->setProperty("SMCProcessorStartStatus", "allocation-failed");
		SYSLOG("scpu", "failed to prepare sensor sampling");
		releaseSamplingResources();
		return false;
	}

	provider->setProperty("SMCProcessorPackageCount", cpuTopology.packageCount, 32);
	provider->setProperty("SMCProcessorLogicalCount", cpuTopology.totalLogical(), 32);
	provider->setProperty("SMCProcessorStartStatus", "read-tjmax");
	mp_rendezvous_no_intrs([](void *cpu) {
		static_cast<SMCProcessor *>(cpu)->readTjmax();
	}, this);

	if (counters.tjmax[0] == 0) {
		SYSLOG("scpu", "tjmax temperature is 0, fallback to predefined");
		// Cannot find this bit in Intel Software Developer manual
		if (cpuGeneration == CPUInfo::CpuGeneration::Penryn && (rdmsr64(MSR_IA32_PLATFORM_ID) & 0x10000000))
			counters.tjmax[0] = 105;
		else
			counters.tjmax[0] = 100;

		for (uint8_t i = 1; i < cpuTopology.packageCount; i++)
			counters.tjmax[i] = counters.tjmax[0];
	}
	DBGLOG("scpu", "read tjmax is %d", counters.tjmax[0]);

	if (!thermalOnDemand) {
		for (uint32_t cpu = 0; cpu < cpuTopology.totalLogical(); ++cpu) {
			threadHandles[cpu] = thread_call_allocate(staticThreadEntry, this);
			if (!threadHandles[cpu]) {
				provider->setProperty("SMCProcessorStartStatus", "thread-allocation-failed");
				SYSLOG("scpu", "Thread for cpu %u cannot be created", cpu);
				releaseSamplingResources();
				return false;
			}
		}
	}

	// Some laptop models start core sensors not with 0, but actually with 1.
	size_t coreOffset = 0;
	auto model = BaseDeviceInfo::get().modelIdentifier;
	auto isdigit = [](auto l) { return l >= '0' && l <= '9'; };
	if (!strncmp(model, "MacBook", strlen("MacBook"))) {
		auto rmodel = model + strlen("MacBook");

		if (!strncmp(rmodel, "Air", strlen("Air"))) {
			// MacBookAir6,1 and above
			const char *suffix = rmodel + strlen("Air");
			if (isdigit(suffix[0]) && (isdigit(suffix[1]) || suffix[0] >= '6'))
				coreOffset = 1;
		} else if (!strncmp(rmodel, "Pro", strlen("Pro"))) {
			const char *suffix = rmodel + strlen("Pro");
			if (isdigit(suffix[0]) && isdigit(suffix[1]) && ((suffix[0] == '1' && suffix[1] >= '3') || suffix[0] > '1')) {
				// MacBookPro13,1 and above
				coreOffset = 1;
			} else {
				// Select MacBookPro models of previous generations (excluding: 10,2; 11,1; 12,x)
				const char *matches[] { "8,", "9,", "10,1", "11,2", "11,3", "11,4", "11,5" };
				for (auto &match : matches) {
					if (!strncmp(suffix, match, strlen(match))) {
						coreOffset = 1;
						break;
					}
				}
			}
		} else if (isdigit(rmodel[0]) && (isdigit(rmodel[1]) || rmodel[0] >= '8')) {
			// MacBook8,1 and above
			coreOffset = 1;
		}
	} else if (!strncmp(model, "Macmini", strlen("Macmini"))) {
		// Macmini8,1 and above
		const char *suffix = model + strlen("Macmini");
		if (isdigit(suffix[0]) && suffix[0] >= '8')
			coreOffset = 1;
	}

	setupKeys(coreOffset);
	provider->setProperty("SMCProcessorEventFlags", counters.eventFlags, 32);
	provider->setProperty("SMCProcessorKeyCount", vsmcPlugin.data.size(), 32);
	setProperty("ThermalOnDemand", thermalOnDemand);
	setProperty("SensorPollingThreads", thermalOnDemand ? 0 : cpuTopology.totalLogical(), 32);
	if (thermalOnDemand)
		refreshCoreTemperatures();

	vsmcNotifier = VirtualSMCAPI::registerHandler(vsmcNotificationHandler, this);
	provider->setProperty("SMCProcessorStartStatus", vsmcNotifier ? "started" : "notifier-failed");
	if (!vsmcNotifier) {
		releaseSamplingResources();
		return false;
	}

	if (!thermalOnDemand) {
		for (uint32_t cpu = 0; cpu < cpuTopology.totalLogical(); ++cpu)
			thread_call_enter1(threadHandles[cpu], reinterpret_cast<thread_call_param_t>(cpu));
		timerEventSource->setTimeoutMS(TimerTimeoutMs * 2);
	}

	DBGLOG("scpu", "starting up cpu sensors done");
	return true;
}

void SMCProcessor::quickReschedule() {
	if (!timerEventScheduled) {
		// Make it 10 times faster
		timerEventScheduled = timerEventSource->setTimeoutMS(TimerTimeoutMs/10) == kIOReturnSuccess;
	}
}

bool SMCProcessor::vsmcNotificationHandler(void *sensors, void *refCon, IOService *vsmc, IONotifier *notifier) {
	if (sensors && vsmc) {
		DBGLOG("scpu", "got vsmc notification");
		auto &plugin = static_cast<SMCProcessor *>(sensors)->vsmcPlugin;
		auto ret = vsmc->callPlatformFunction(VirtualSMCAPI::SubmitPlugin, true, sensors, &plugin, nullptr, nullptr);
		if (ret == kIOReturnSuccess) {
			DBGLOG("scpu", "submitted plugin");
			return true;
		} else if (ret != kIOReturnUnsupported) {
			SYSLOG("scpu", "plugin submission failure %X", ret);
		} else {
			DBGLOG("scpu", "plugin submission to non vsmc");
		}
	} else {
		SYSLOG("scpu", "got null vsmc notification");
	}
	return false;
}

void SMCProcessor::stop(IOService *provider) {
	SYSLOG("scpu", "called stop!!!");
}

EXPORT extern "C" kern_return_t ADDPR(kern_start)(kmod_info_t *, void *) {
	// Report success but actually do not start and let I/O Kit unload us.
	// This works better and increases boot speed in some cases.
	lilu_get_boot_args("liludelay", &ADDPR(debugPrintDelay), sizeof(ADDPR(debugPrintDelay)));
	ADDPR(debugEnabled) = checkKernelArgument("-vsmcdbg") || checkKernelArgument("-scpudbg") || checkKernelArgument("-liludbgall");
	return KERN_SUCCESS;
}

EXPORT extern "C" kern_return_t ADDPR(kern_stop)(kmod_info_t *, void *) {
	// It is not safe to unload VirtualSMC plugins!
	return KERN_FAILURE;
}
