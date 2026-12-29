//
// SPDX-License-Identifier: LGPL-3.0-or-later
//
#include "inet/linklayer/configurator/gatescheduling/common/ReactiveGateScheduleConfigurator.h"

#include <algorithm>
#include <chrono>
#include "inet/linklayer/ethernet/common/MacForwardingTable.h"
#include "inet/queueing/gate/PeriodicGate.h"
#include "inet/queueing/queue/PacketQueue.h"
#include "inet/networklayer/common/L3AddressResolver.h"
#include "inet/networklayer/contract/IInterfaceTable.h"
#include <cmath>
#include <deque>

namespace inet {

Define_Module(ReactiveGateScheduleConfigurator);

static simtime_t cycleModulo(simtime_t a, simtime_t b)
{
    int64_t n = (int64_t)floor(a.dbl() / b.dbl());
    simtime_t r = a - n * b;
    if (r < 0) r += b;
    if (r >= b) r -= b;
    return r;
}

void ReactiveGateScheduleConfigurator::initialize(int stage)
{
    if (stage == INITSTAGE_LOCAL) {
        gateCycleDuration = par("gateCycleDuration");
        configuration = check_and_cast<cValueArray *>(par("configuration").objectValue());
        deployTimer = new cMessage("deployReconfiguration");
        protectTimer = new cMessage("protectStaticForwardingEntries");
        protectTimer->setSchedulingPriority(-100); // before any packet at t = 0
        scheduleAt(0, protectTimer);
        staleFrameTimeout = par("staleFrameTimeout");
        staleFrameTimer = new cMessage("dropStaleFrames");
        detectTimer = new cMessage("failureDetected");
        computationTimeSignal = registerSignal("computationTime");
        rejectedFlowsSignal = registerSignal("rejectedFlows");
    }
    else if (stage == INITSTAGE_GATE_SCHEDULE_CONFIGURATION) {
        double t = computeAndMeasure();
        EV_INFO << "Initial CNC computation took " << t * 1e3 << " ms (wall-clock)" << EV_ENDL;
        // at startup the stream forwarding comes from the StreamRedundancyConfigurator's own configuration
        // (same design-time paths); configuring it here as well would make it compute twice without
        // resetting its state, which leaves stale VLAN mappings in some switches
        configureGateScheduling();
        configureApplicationOffsets();
    }
}

void ReactiveGateScheduleConfigurator::handleParameterChange(const char *name)
{
    if (!strcmp(name, "reconfigure")) {
        // the scenario changes this parameter at the instant of the failure; the CNC only learns about
        // the failure after the failure detection time (e.g. CFM continuity check loss, 802.1ag)
        failureTime = simTime();
        simtime_t detection = par("failureDetectionTime");
        if (detectTimer->isScheduled())
            cancelEvent(detectTimer);
        if (detection > 0)
            scheduleAfter(detection, detectTimer);
        else
            reconfigureNow();
    }
    else if (!strcmp(name, "configuration")) {
        configuration = check_and_cast<cValueArray *>(par("configuration").objectValue());
    }
}

void ReactiveGateScheduleConfigurator::reconfigureNow()
{
    {
        if (simTime() > failureTime)
            std::cout << "[CNC] t=" << simTime() << " s: failure detected (" << (simTime() - failureTime) * 1e3 << " ms after the failure)" << std::endl;
        if (deployTimer->isScheduled())
            cancelEvent(deployTimer);
        // flows whose configured (design-time) path uses a failed link lose that path -> shortest path is recomputed
        auto original = check_and_cast<cValueArray *>(par("configuration").objectValue());
        auto updated = original->dup();
        for (int i = 0; i < updated->size(); i++) {
            auto entry = check_and_cast<cValueMap *>(updated->get(i).objectValue());
            if (entry->containsKey("pathFragments")) {
                // FRER flow (several disjoint member paths): it is left exactly as it is. Its frames still
                // arrive over the surviving path and keeping its gate windows unchanged means that no other
                // flow is disturbed by the reconfiguration (that is the point of FRER: no reaction needed).
                auto fragments = check_and_cast<cValueArray *>(entry->get("pathFragments").objectValue());
                if (fragments->size() > 1)
                    continue;
            }
            if (entry->containsKey("pathFragments") && pathUsesFailedLink(check_and_cast<cValueArray *>(entry->get("pathFragments").objectValue()))) {
                EV_INFO << "Flow uses a failed link, rerouting" << EV_FIELD(entry) << EV_ENDL;
                entry->erase("pathFragments");
                reroutedFlows.insert(entry->get("name").stdstringValue());
            }
        }
        delete reconfiguredConfiguration;
        reconfiguredConfiguration = updated;
        configuration = updated;
        reconfiguring = true;
        rejectedFlows.clear();
        // 1) compute new routes + Qbv schedules on the current topology and measure how long it really takes
        auto savedOffsets = previousStartOffsets;
        double computationTime = computeAndMeasure();
        std::cout << "[CNC] computation phases (ms): topology " << phaseSeconds[0] * 1e3 << ", flow input + routing " << phaseSeconds[1] * 1e3
                  << ", Qbv scheduling " << phaseSeconds[2] * 1e3 << std::endl;
        if ((int)par("timingRepetitions") > 1) {
            auto finalOffsets = previousStartOffsets;
            auto finalRejected = rejectedFlows;
            previousStartOffsets = savedOffsets;
            measureComputationRepeatedly();
            // leave exactly the state of the first computation for the deployment
            previousStartOffsets = savedOffsets;
            rejectedFlows.clear();
            computeAndMeasure();
            ASSERT(rejectedFlows == finalRejected);
            (void)finalOffsets;
        }
        emit(computationTimeSignal, computationTime);
        emit(rejectedFlowsSignal, (double)rejectedFlows.size());
        std::cout << "[CNC] rerouted flows: " << reroutedFlows.size() << ", rejected (no zero-wait placement): " << rejectedFlows.size() << std::endl;
        EV_INFO << "CNC reconfiguration computed" << EV_FIELD(computationTime) << EV_ENDL;
        // 2) deploy only after the measured computation time has elapsed in simulation time; like 802.1Qbv's
        //    AdminBaseTime/ConfigChangeTime, the new GCLs take effect at the next gate cycle boundary
        simtime_t ready = simTime() + (par("deployAfterMeasuredComputationTime").boolValue() ? computationTime : 0);
        int64_t cycles = (int64_t)ceil(ready.dbl() / gateCycleDuration.dbl());
        simtime_t deployTime = cycles * gateCycleDuration;
        std::cout << "[CNC] t=" << simTime() << " s: new routes + GCLs computed in " << computationTime * 1e3
                  << " ms (wall-clock); deployment at the next cycle boundary t=" << deployTime << " s" << std::endl;
        lastComputationTime = computationTime;
        lastDeployTime = deployTime;
        scheduleAt(deployTime, deployTimer);
    }
}

void ReactiveGateScheduleConfigurator::handleMessage(cMessage *msg)
{
    if (msg == deployTimer) {
        std::cout << "[CNC] t=" << simTime() << " s: new routes + GCLs deployed" << std::endl;
        deploy();
    }
    else if (msg == detectTimer)
        reconfigureNow();
    else if (msg == protectTimer)
        protectStaticForwardingEntries();
    else if (msg == staleFrameTimer) {
        dropStaleFrames();
        scheduleAfter(gateCycleDuration, staleFrameTimer);
    }
    else
        throw cRuntimeError("Unknown message");
}

void ReactiveGateScheduleConfigurator::extractTopology(Topology& topology)
{
    EagerGateScheduleConfigurator::extractTopology(topology);
    // a failed link (channel disabled at runtime) must not be used by the new routes
    for (int i = 0; i < topology.getNumNodes(); i++) {
        auto node = topology.getNode(i);
        for (int j = 0; j < node->getNumOutLinks(); j++) {
            auto link = node->getLinkOut(j);
            auto channel = link->getLinkOutLocalGate()->getChannel();
            if (channel != nullptr && channel->isDisabled())
                link->disable();
        }
    }
}

// INET 4.7.0: PeriodicGate restarts its cycle at the moment its parameters change (the offset is relative
// to "now"), so a schedule installed at runtime would be phase shifted by (now mod cycle) with respect to the
// talkers and the other gates. The offset is corrected so that every gate stays aligned to the global cycle.
static void alignGatesRecursively(cModule *module, simtime_t now)
{
    for (cModule::SubmoduleIterator it(module); !it.end(); ++it) {
        if (auto gate = dynamic_cast<queueing::PeriodicGate *>(*it)) {
            auto durations = check_and_cast<cValueArray *>(gate->par("durations").objectValue());
            simtime_t total = 0;
            for (int i = 0; i < durations->size(); i++)
                total += SimTime(durations->get(i).doubleValueInUnit("s"));
            if (total > 0) {
                // exact (integer) arithmetic: rounding errors of a few ps would make frames arrive just after
                // their window opened, the implicit guard band would then hold them for a whole period
                simtime_t shift = SimTime::fromRaw(now.raw() % total.raw());
                if (shift != 0)
                    gate->par("offset") = (SimTime(gate->par("offset").doubleValue()) + shift).dbl();
            }
        }
        else
            alignGatesRecursively(*it, now);
    }
}

void ReactiveGateScheduleConfigurator::alignGatesToGlobalCycle()
{
    alignGatesRecursively(getSystemModule(), simTime());
}

// Frames that wait longer than staleFrameTimeout (far beyond any deadline) are discarded. After a runtime
// reconfiguration some frames were queued for gate windows that no longer exist (old routes / old VLAN IDs);
// in a single FIFO queue such a frame would block every later frame forever (head-of-line blocking).
static void dropStaleRecursively(cModule *module, simtime_t now, simtime_t timeout, long& count)
{
    for (cModule::SubmoduleIterator it(module); !it.end(); ++it) {
        if (auto queue = dynamic_cast<queueing::PacketQueue *>(*it)) {
            for (int i = queue->getNumPackets() - 1; i >= 0; i--) {
                auto packet = queue->getPacket(i);
                if (now - packet->getCreationTime() > timeout) {
                    cMethodCallContextSwitcher ctx(queue);
                    ctx.methodCall("dropStaleFrame");
                    queue->removePacket(packet);
                    delete packet;
                    count++;
                }
            }
        }
        else
            dropStaleRecursively(*it, now, timeout, count);
    }
}

void ReactiveGateScheduleConfigurator::dropStaleFrames()
{
    dropStaleRecursively(getSystemModule(), simTime(), staleFrameTimeout, numStaleFramesDropped);
}

void ReactiveGateScheduleConfigurator::finish()
{
    recordScalar("staleFramesDropped", numStaleFramesDropped);
    if (failureTime >= 0) {
        recordScalar("failureTime", failureTime, "s");
        recordScalar("failureDetectionTime", par("failureDetectionTime").doubleValue(), "s");
        recordScalar("computationTime", lastComputationTime, "s");
        recordScalar("deployTime", lastDeployTime, "s");
        recordScalar("reroutedFlows", reroutedFlows.size());
        recordScalar("rejectedFlowCount", rejectedFlows.size());
    }
}

// Rerouted flows get a new transmit offset; the talker (packet source) is re-phased so that its next
// packet is produced at the new offset. Rejected flows are stopped (their talker is told to stop sending).
void ReactiveGateScheduleConfigurator::updateTalkers()
{
    auto fes = getSimulation()->getFES();
    for (auto flow : gateSchedulingInput->flows) {
        bool rejected = rejectedFlows.count(flow->name) != 0;
        if (!rejected && (reroutedFlows.count(flow->name) == 0 || !par("rephaseTalkers").boolValue()))
            continue;
        auto source = check_and_cast<cSimpleModule *>(flow->startApplication->module->getSubmodule("source"));
        cMessage *timer = nullptr;
        for (int i = 0; i < fes->getLength(); i++) {
            auto msg = dynamic_cast<cMessage *>(fes->get(i));
            if (msg != nullptr && msg->isSelfMessage() && msg->getArrivalModule() == source) { timer = msg; break; }
        }
        if (timer == nullptr)
            continue;
        cMethodCallContextSwitcher ctx(source);
        ctx.methodCall("updateTalker");
        source->cancelEvent(timer);
        if (rejected) {
            std::cout << "[CNC] flow stopped (rejected): " << flow->name << std::endl;
            continue;
        }
        simtime_t interval = flow->startApplication->packetInterval;
        simtime_t offset = gateSchedulingOutput->applicationStartTimes[flow->startApplication];
        // next production time t >= now with t = offset (mod gate cycle) + k * interval
        int64_t k = (int64_t)ceil((simTime() - offset).dbl() / interval.dbl());
        simtime_t next = offset + k * interval;
        while (next < simTime()) next += interval;
        source->scheduleAt(next, timer);
    }
}

bool ReactiveGateScheduleConfigurator::pathUsesFailedLink(const cValueArray *pathFragments) const
{
    auto network = getSystemModule();
    for (int i = 0; i < pathFragments->size(); i++) {
        auto nodes = check_and_cast<cValueArray *>(pathFragments->get(i).objectValue());
        for (int j = 0; j + 1 < nodes->size(); j++) {
            auto a = network->getSubmodule(nodes->get(j).stringValue());
            auto b = network->getSubmodule(nodes->get(j + 1).stringValue());
            if (a == nullptr || b == nullptr)
                continue;
            for (cModule::GateIterator it(a); !it.end(); ++it) {
                cGate *gate = *it;
                if (gate->getType() != cGate::OUTPUT || gate->getNextGate() == nullptr || gate->getNextGate()->getOwnerModule() != b)
                    continue;
                auto channel = gate->getChannel();
                if (channel != nullptr && channel->isDisabled())
                    return true;
            }
        }
    }
    return false;
}

// INET 4.7.0: MacForwardingTable::setUnicastAddressForwardingInterface stores a NEW configured entry with
// insertionTime = -1, so the relay's MAC learning overwrites it (only re-set entries get the "manual" mark).
// With many streams the same (MAC, VLAN) key is also learned from reverse traffic, which redirected frames
// to ports that have no gate window for them. Setting every configured entry a second time marks it manual.
void ReactiveGateScheduleConfigurator::protectStaticForwardingEntries()
{
    for (cModule::SubmoduleIterator it(getSystemModule()); !it.end(); ++it) {
        auto macTable = dynamic_cast<MacForwardingTable *>((*it)->getSubmodule("macTable"));
        if (macTable == nullptr)
            continue;
        auto interfaceTable = check_and_cast<IInterfaceTable *>((*it)->getSubmodule("interfaceTable"));
        auto entries = check_and_cast<cValueArray *>(macTable->par("forwardingTable").objectValue());
        for (int i = 0; i < entries->size(); i++) {
            auto entry = check_and_cast<cValueMap *>(entries->get(i).objectValue());
            unsigned int vlan = entry->containsKey("vlan") ? (unsigned int)entry->get("vlan").intValue() : 0;
            L3Address address;
            if (!L3AddressResolver().tryResolve(entry->get("address").stringValue(), address, L3AddressResolver::ADDR_MAC) || address.toMac().isMulticast())
                continue;
            auto networkInterface = interfaceTable->findInterfaceByName(entry->get("interface").stringValue());
            if (networkInterface != nullptr)
                macTable->setUnicastAddressForwardingInterface(networkInterface->getInterfaceId(), address.toMac(), vlan);
        }
    }
}

void ReactiveGateScheduleConfigurator::computeConfiguration()
{
    // same steps as GateScheduleConfiguratorBase::computeConfiguration, each phase timed separately
    auto t0 = std::chrono::steady_clock::now();
    delete topology;
    topology = new Topology();
    extractTopology(*topology);
    auto t1 = std::chrono::steady_clock::now();
    gateSchedulingInput = createGateSchedulingInput();
    auto t2 = std::chrono::steady_clock::now();
    gateSchedulingOutput = computeGateScheduling(*gateSchedulingInput);
    auto t3 = std::chrono::steady_clock::now();
    phaseSeconds[0] = std::chrono::duration<double>(t1 - t0).count();
    phaseSeconds[1] = std::chrono::duration<double>(t2 - t1).count();
    phaseSeconds[2] = std::chrono::duration<double>(t3 - t2).count();
}

void ReactiveGateScheduleConfigurator::measureComputationRepeatedly()
{
    int n = par("timingRepetitions");
    auto savedOffsets = previousStartOffsets;
    std::vector<double> total, sched;
    for (int i = 0; i < n; i++) {
        previousStartOffsets = savedOffsets;
        rejectedFlows.clear();
        total.push_back(computeAndMeasure());
        sched.push_back(phaseSeconds[2]);
    }
    auto stats = [] (std::vector<double> v, const char *what) {
        std::sort(v.begin(), v.end());
        double sum = 0; for (double x : v) sum += x;
        auto q = [&] (double p) { return v[std::min(v.size() - 1, (size_t)std::ceil(p * v.size()) - 1)]; };
        std::cout << "[CNC] " << what << " (n=" << v.size() << ", ms): min " << v.front() * 1e3 << ", median " << q(0.5) * 1e3
                  << ", mean " << sum / v.size() * 1e3 << ", p95 " << q(0.95) * 1e3 << ", max " << v.back() * 1e3 << std::endl;
    };
    stats(total, "total computation");
    stats(sched, "Qbv scheduling only");
    std::sort(total.begin(), total.end());
    recordScalar("computationTimeMedian", total[total.size() / 2], "s");
    recordScalar("computationTimeMax", total.back(), "s");
}

double ReactiveGateScheduleConfigurator::computeAndMeasure()
{
    auto start = std::chrono::steady_clock::now();
    clearConfiguration();
    computeConfiguration(); // topology extraction + shortest paths + Qbv gate scheduling
    auto end = std::chrono::steady_clock::now();
    for (auto& it : gateSchedulingOutput->applicationStartTimes)
        for (auto flow : gateSchedulingInput->flows)
            if (flow->startApplication == it.first)
                previousStartOffsets[flow->name] = it.second;
    return std::chrono::duration<double>(end - start).count();
}

void ReactiveGateScheduleConfigurator::deploy()
{
    configureStreams();          // forwarding along the newly computed paths
    if (reconfiguring)
        protectStaticForwardingEntries();
    configureGateScheduling();   // gate control lists of every port
    if (!reconfiguring)
        configureApplicationOffsets();
    else {
        alignGatesToGlobalCycle();
        updateTalkers();
        // frames queued under the old configuration may have no gate window any more and would block the FIFO
        if (staleFrameTimeout > 0 && !staleFrameTimer->isScheduled())
            scheduleAfter(0, staleFrameTimer);
    } // CNC sends the new transmit offset to the talkers of rerouted flows (802.1Qcc)
}

void ReactiveGateScheduleConfigurator::configureStreams()
{
    const char *path = par("streamRedundancyConfiguratorModule");
    if (strlen(path) == 0)
        return;
    auto streamRedundancyConfigurator = getModuleByPath(path);
    auto streams = new cValueArray();
    for (auto flow : gateSchedulingInput->flows) {
        if (rejectedFlows.count(flow->name))
            continue;
        // every path fragment is a separate member stream tree (several fragments = FRER replication)
        auto trees = new cValueArray();
        for (auto pathFragment : flow->pathFragments) {
            auto nodes = new cValueArray();
            for (auto networkNode : pathFragment->networkNodes)
                nodes->add(networkNode->module->getFullName());
            auto tree = new cValueArray();
            tree->add(nodes);
            trees->add(tree);
        }
        auto stream = new cValueMap();
        stream->set("name", flow->name.c_str());
        stream->set("source", flow->startApplication->device->module->getFullName());
        stream->set("destination", flow->endDevice->module->getFullName());
        // The filter (expr(...)) is an object. The StreamRedundancyConfigurator copies it by reference into the
        // stream identifiers of the switches, so it must stay alive as long as they do: it is taken from the
        // configuration parameter given in the ini file (owned by this module, deleted with it), never from a
        // temporary copy that is freed earlier (that left dangling filters and crashed at network deletion).
        cValue packetFilter("*");
        auto original = check_and_cast<cValueArray *>(par("configuration").objectValue());
        for (int i = 0; i < original->size(); i++) {
            auto entry = check_and_cast<cValueMap *>(original->get(i).objectValue());
            if (entry->get("name").stdstringValue() == flow->name && entry->containsKey("packetFilter"))
                packetFilter = entry->get("packetFilter");
        }
        stream->set("packetFilter", packetFilter);
        stream->set("trees", trees);
        streams->add(stream);
    }
    // INET 4.7.0: the StreamRedundancyConfigurator only overwrites a node's stream identification /
    // splitting / merging / coding / forwarding parameters when the node still needs entries of that kind,
    // so obsolete entries survive a reconfiguration (e.g. a switch keeps splitting a former FRER stream).
    // All such tables are cleared first; the configurator then fills in exactly what the new paths need.
    if (reconfiguring) {
        for (cModule::SubmoduleIterator it(getSystemModule()); !it.end(); ++it) {
            cModule *node = *it;
            for (auto path : {".bridging.streamIdentifier.identifier", ".bridging.streamCoder.decoder", ".bridging.streamCoder.encoder"})
                if (auto m = node->findModuleByPath(path))
                    m->par("mapping").setObjectValue(new cValueArray());
            for (auto path : {".bridging.streamRelay.splitter", ".bridging.streamRelay.merger"})
                if (auto m = node->findModuleByPath(path))
                    m->par("mapping").setObjectValue(new cValueMap());
            if (auto m = node->findModuleByPath(".macTable"))
                m->par("forwardingTable").setObjectValue(new cValueArray());
        }
    }
    streamRedundancyConfigurator->par("configuration").setObjectValue(streams);
}


// ---------------------------------------------------------------------------------------------
// Corrections of the Eager heuristic (INET 4.7.0) needed for multi-period traffic:
//  1) slot conflicts are checked modulo the gate cycle (a slot at t + cycle collides with a slot at t);
//     the original compares absolute times, so repetitions that wrap around the cycle may overlap;
//  2) after moving a slot, all existing slots are rechecked (the original restarts at index 1);
//  4) all packets of a flow are reserved in one pass (the original first places the first packet of
//     every flow, so later flows can take the slots that earlier flows need for their other packets);
//  3) the stream start offset is chosen so that EVERY packet of the cycle fits without waiting
//     (zero-wait); the original only checks the first packet, later packets may wait at the
//     source behind other streams' windows, which breaks FIFO order and blocks the queue.
// ---------------------------------------------------------------------------------------------
EagerGateScheduleConfigurator::Output *ReactiveGateScheduleConfigurator::computeGateScheduling(const Input& input) const
{
    std::map<NetworkInterface *, std::vector<Slot>> interfaceSchedules;
    auto output = new Output();
    // one pass: every packet of the cycle of a flow is reserved before the next flow is placed;
    // during a reconfiguration the unaffected flows are placed first, with their previous offsets
    // INET sorts the flows only by PCP with std::sort, which is not stable: flows of equal PCP end up in an
    // order that depends on the C++ standard library (e.g. libstdc++ on Linux vs libc++ on Windows), so the
    // schedule differed between platforms. Ties are broken by the flow name to make the result reproducible.
    std::vector<Input::Flow *> flows(input.flows.begin(), input.flows.end());
    std::sort(flows.begin(), flows.end(), [] (const Input::Flow *a, const Input::Flow *b) {
        if (a->startApplication->pcp != b->startApplication->pcp)
            return a->startApplication->pcp > b->startApplication->pcp;
        if (a->startApplication->packetInterval != b->startApplication->packetInterval)
            return a->startApplication->packetInterval < b->startApplication->packetInterval;
        return a->name < b->name;
    });
    if (reconfiguring)
        std::stable_partition(flows.begin(), flows.end(), [&] (Input::Flow *f) { return reroutedFlows.count(f->name) == 0; });
    for (auto flow : flows) {
        int count = gateCycleDuration / flow->startApplication->packetInterval;
        if (gateCycleDuration != count * flow->startApplication->packetInterval)
            throw cRuntimeError("Gate cycle duration must be a multiple of the application packet interval");
        simtime_t startOffset = computeStreamStartOffset(*flow, interfaceSchedules);
        if (startOffset < 0)
            continue; // rejected
        output->applicationStartTimes[flow->startApplication] = startOffset;
        addGateScheduling(*flow, 0, count, startOffset, interfaceSchedules);
    }
    for (auto networkNode : input.networkNodes) {
        for (auto port : networkNode->ports) {
            auto& schedules = output->gateSchedules[port];
            auto& slots = interfaceSchedules[check_and_cast<NetworkInterface *>(port->module)];
            for (int gateIndex = 0; gateIndex < port->numGates; gateIndex++) {
                auto schedule = new Output::Schedule();
                schedule->port = port;
                schedule->gateIndex = gateIndex;
                schedule->cycleStart = 0;
                schedule->cycleDuration = gateCycleDuration;
                for (auto& slot : slots) {
                    if (slot.gateOpenIndex == gateIndex) {
                        simtime_t slotStart = slot.gateOpenTime;
                        simtime_t slotEnd = slot.gateCloseTime;
                        simtime_t slotDuration = slot.gateCloseTime - slot.gateOpenTime;
                        if (slotStart < gateCycleDuration && slotEnd > gateCycleDuration) {
                            Output::Slot scheduleSlot;
                            scheduleSlot.start = slotStart;
                            scheduleSlot.duration = gateCycleDuration - slotStart;
                            schedule->slots.push_back(scheduleSlot);
                            scheduleSlot.start = 0;
                            scheduleSlot.duration = slotDuration - scheduleSlot.duration;
                            schedule->slots.push_back(scheduleSlot);
                        }
                        else {
                            Output::Slot scheduleSlot;
                            scheduleSlot.start = cycleModulo(slotStart, gateCycleDuration);
                            scheduleSlot.duration = slotDuration;
                            schedule->slots.push_back(scheduleSlot);
                        }
                    }
                }
                auto& slots = schedule->slots;
                std::sort(slots.begin(), slots.end(), [] (const Output::Slot& slot1, const Output::Slot& slot2) {
                    return slot1.start < slot2.start;
                });
                schedules.push_back(schedule);
            }
        }
    }
    return output;
}

simtime_t ReactiveGateScheduleConfigurator::findFreeGateOpenTime(const std::vector<Slot>& schedule, simtime_t gateOpenTime, simtime_t duration, simtime_t interFrameGap) const
{
    simtime_t cycle = gateCycleDuration;
    bool moved = true;
    while (moved) {
        moved = false;
        for (auto& slot : schedule) {
            // align the existing slot to the cycle instance closest to the candidate
            simtime_t delta = gateOpenTime - slot.gateOpenTime;
            int64_t k = (int64_t)floor(delta.dbl() / cycle.dbl());
            for (int64_t m = k - 1; m <= k + 1; m++) {
                simtime_t open = slot.gateOpenTime + m * cycle;
                simtime_t close = slot.gateCloseTime + m * cycle;
                if (close + interFrameGap <= gateOpenTime || gateOpenTime + duration + interFrameGap <= open)
                    continue;
                gateOpenTime = close + interFrameGap;
                moved = true;
            }
        }
    }
    return gateOpenTime;
}

simtime_t ReactiveGateScheduleConfigurator::computeStreamStartOffset(Input::Flow& flow, std::map<NetworkInterface *, std::vector<Slot>>& interfaceSchedules) const
{
    if (reconfiguring && (reroutedFlows.count(flow.name) == 0 || !par("rephaseTalkers").boolValue())) {
        auto it = previousStartOffsets.find(flow.name);
        if (it != previousStartOffsets.end()) {
            if (reroutedFlows.count(flow.name) != 0) {
                // keep the talker phase: the new path must be free without waiting, otherwise reject
                simtime_t interval = flow.startApplication->packetInterval;
                int count = gateCycleDuration / interval;
                for (int index = 0; index < count; index++)
                    if (computeStartOffsetForPathFragments(flow, flow.startApplication->device->module->getFullName(), it->second + index * interval, interfaceSchedules) != 0) {
                        rejectedFlows.insert(flow.name);
                        return -1;
                    }
            }
            return it->second; // unaffected flows keep their schedule (incremental reconfiguration)
        }
    }
    auto source = flow.startApplication->device->module;
    simtime_t interval = flow.startApplication->packetInterval;
    int count = gateCycleDuration / interval;
    simtime_t startOffset = 0;
    while (true) {
        simtime_t maxShift = 0;
        for (int index = 0; index < count; index++) {
            simtime_t shift = computeStartOffsetForPathFragments(flow, source->getFullName(), startOffset + index * interval, interfaceSchedules);
            if (shift > maxShift)
                maxShift = shift;
        }
        if (maxShift == 0)
            return startOffset;
        startOffset += maxShift;
        if (startOffset >= interval && reconfiguring) {
            // admission control: a rerouted flow that cannot be placed without waiting is rejected
            // (waiting frames would block the FIFO queue of the other flows)
            rejectedFlows.insert(flow.name);
            return -1;
        }
        if (startOffset >= interval) {
            // no zero-wait placement exists: fall back to the original Eager placement (packets may wait in switches)
            EV_WARN << "No zero-wait start offset, falling back to waiting placement" << EV_FIELD(flow.name) << EV_ENDL;
            std::cout << "[CNC] warning: " << flow.name << ": no zero-wait placement, using waiting placement" << std::endl;
            return EagerGateScheduleConfigurator::computeStreamStartOffset(flow, interfaceSchedules);
        }
    }
}

simtime_t ReactiveGateScheduleConfigurator::computeStartOffsetForPathFragments(Input::Flow& flow, std::string startNetworkNodeName, simtime_t startTime, std::map<NetworkInterface *, std::vector<Slot>>& interfaceSchedules) const
{
    auto destination = flow.endDevice->module;
    b packetLength = flow.startApplication->packetLength;
    simtime_t result = 0;
    std::deque<std::tuple<std::string, simtime_t, std::vector<std::string>>> todos;
    todos.push_back({startNetworkNodeName, startTime, {}});
    while (!todos.empty()) {
        auto todo = todos.front();
        todos.pop_front();
        simtime_t startOffsetShift = 0;
        for (auto pathFragment : flow.pathFragments) {
            if (!strcmp(pathFragment->networkNodes.front()->module->getFullName(), std::get<0>(todo).c_str())) {
                simtime_t nextGateOpenTime = std::get<1>(todo);
                std::vector<std::string> extendedPath = std::get<2>(todo);
                for (size_t i = 0; i < pathFragment->networkNodes.size() - 1; i++) {
                    auto networkNodeName = pathFragment->networkNodes[i]->module->getFullName();
                    extendedPath.push_back(networkNodeName);
                    auto networkNode = getParentModule()->getSubmodule(networkNodeName);
                    auto node = (Node *)topology->getNodeFor(networkNode);
                    auto link = (Link *)findLinkOut(node, pathFragment->networkNodes[i + 1]->module->getFullName());
                    auto interface = link->sourceInterface;
                    auto networkInterface = interface->networkInterface;
                    auto& interfaceSchedule = interfaceSchedules[networkInterface];
                    bps interfaceDatarate = bps(networkInterface->getDatarate());
                    simtime_t transmissionDuration = (packetLength / interfaceDatarate).get<s>();
                    simtime_t interFrameGap = (b(96) / interfaceDatarate).get<s>();
                    auto channel = dynamic_cast<cDatarateChannel *>(networkInterface->getTxTransmissionChannel());
                    simtime_t propagationDelay = channel != nullptr ? channel->getDelay() : 0;
                    simtime_t gateOpenDuration = transmissionDuration;
                    simtime_t gateOpenTime = nextGateOpenTime;
                    simtime_t gateCloseTime = gateOpenTime + gateOpenDuration;
                    gateOpenTime = findFreeGateOpenTime(interfaceSchedule, gateOpenTime, gateOpenDuration, interFrameGap);
                    gateCloseTime = gateOpenTime + gateOpenDuration;
                    simtime_t gateOpenDelay = gateOpenTime - nextGateOpenTime;
                    if (gateOpenDelay != 0) {
                        startOffsetShift += gateOpenDelay;
                        break;
                    }
                    nextGateOpenTime = gateCloseTime + propagationDelay;
                }
                auto endNetworkNodeName = pathFragment->networkNodes.back()->module->getFullName();
                if (endNetworkNodeName != destination->getFullName() && std::find(extendedPath.begin(), extendedPath.end(), endNetworkNodeName) == extendedPath.end())
                    todos.push_back({endNetworkNodeName, nextGateOpenTime, extendedPath});
            }
        }
        result += startOffsetShift;
    }
    return result;
}

void ReactiveGateScheduleConfigurator::addGateSchedulingForPathFragments(Input::Flow& flow, std::string startNetworkNodeName, simtime_t startTime, int index, std::map<NetworkInterface *, std::vector<Slot>>& interfaceSchedules) const
{
    auto destination = flow.endDevice->module;
    auto pcp = flow.startApplication->pcp;
    b packetLength = flow.startApplication->packetLength;
    // FRER: member paths that share a link at the same time carry ONE frame (e.g. talker -> first switch
    // before replication), so they share one gate window. Reserving it twice shifted the second member
    // path by one frame time, i.e. its frames waited in the switch and blocked the queue (HOL).
    std::map<std::pair<NetworkInterface *, simtime_t>, std::pair<simtime_t, simtime_t>> sharedSlots;
    std::deque<std::tuple<std::string, simtime_t, std::vector<std::string>>> todos;
    todos.push_back({startNetworkNodeName, startTime, {}});
    while (!todos.empty()) {
        auto todo = todos.front();
        todos.pop_front();
        for (auto pathFragment : flow.pathFragments) {
            if (!strcmp(pathFragment->networkNodes.front()->module->getFullName(), std::get<0>(todo).c_str())) {
                simtime_t nextGateOpenTime = std::get<1>(todo);
                std::vector<std::string> extendedPath = std::get<2>(todo);
                for (size_t i = 0; i < pathFragment->networkNodes.size() - 1; i++) {
                    auto networkNodeName = pathFragment->networkNodes[i]->module->getFullName();
                    extendedPath.push_back(networkNodeName);
                    auto networkNode = getParentModule()->getSubmodule(networkNodeName);
                    auto node = (Node *)topology->getNodeFor(networkNode);
                    auto link = (Link *)findLinkOut(node, pathFragment->networkNodes[i + 1]->module->getFullName());
                    auto interface = link->sourceInterface;
                    auto networkInterface = interface->networkInterface;
                    auto& interfaceSchedule = interfaceSchedules[networkInterface];
                    bps interfaceDatarate = bps(networkInterface->getDatarate());
                    simtime_t transmissionDuration = (packetLength / interfaceDatarate).get<s>();
                    simtime_t interFrameGap = (b(96) / interfaceDatarate).get<s>();
                    auto channel = dynamic_cast<cDatarateChannel *>(networkInterface->getTxTransmissionChannel());
                    simtime_t propagationDelay = channel != nullptr ? channel->getDelay() : 0;
                    simtime_t gateOpenDuration = transmissionDuration;
                    simtime_t gateOpenTime = nextGateOpenTime;
                    simtime_t gateCloseTime = gateOpenTime + gateOpenDuration;
                    auto sharedKey = std::make_pair(networkInterface, nextGateOpenTime);
                    auto shared = sharedSlots.find(sharedKey);
                    if (shared != sharedSlots.end()) {
                        nextGateOpenTime = shared->second.second + propagationDelay;
                        continue;
                    }
                    gateOpenTime = findFreeGateOpenTime(interfaceSchedule, gateOpenTime, gateOpenDuration, interFrameGap);
                    gateCloseTime = gateOpenTime + gateOpenDuration;
                    sharedSlots[sharedKey] = {gateOpenTime, gateCloseTime};
                    simtime_t extraDelay = gateOpenTime - nextGateOpenTime;
                    EV_DEBUG << "Extending gate scheduling for stream reservation" << EV_FIELD(networkNode) << EV_FIELD(networkInterface) << EV_FIELD(pcp) << EV_FIELD(interfaceDatarate) << EV_FIELD(packetLength) << EV_FIELD(index) << EV_FIELD(startTime, startTime.ustr()) << EV_FIELD(gateOpenTime, gateOpenTime.ustr()) << EV_FIELD(gateCloseTime, gateCloseTime.ustr()) << EV_FIELD(gateOpenDuration, gateOpenDuration.ustr()) << EV_FIELD(extraDelay, extraDelay.ustr()) << EV_ENDL;
                    if (gateCloseTime > startTime + gateCycleDuration)
                        throw cRuntimeError("Gate scheduling doesn't fit into cycle duration");
                    Slot entry;
                    entry.gateOpenIndex = flow.gateIndex;
                    entry.gateOpenTime = gateOpenTime;
                    entry.gateCloseTime = gateCloseTime;
                    interfaceSchedule.push_back(entry);
                    nextGateOpenTime = gateCloseTime + propagationDelay;
                }
                auto endNetworkNodeName = pathFragment->networkNodes.back()->module->getFullName();
                if (endNetworkNodeName == destination->getFullName() && nextGateOpenTime - startTime > flow.startApplication->maxLatency)
                    throw cRuntimeError("Cannot fit scheduling int maximum allowed latency");
                if (endNetworkNodeName != destination->getFullName() && std::find(extendedPath.begin(), extendedPath.end(), endNetworkNodeName) == extendedPath.end())
                    todos.push_back({endNetworkNodeName, nextGateOpenTime, extendedPath});
            }
        }
    }
}

} // namespace inet
