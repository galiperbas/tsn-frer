//
// SPDX-License-Identifier: LGPL-3.0-or-later
//
#ifndef __INET_REACTIVEGATESCHEDULECONFIGURATOR_H
#define __INET_REACTIVEGATESCHEDULECONFIGURATOR_H

#include "inet/linklayer/configurator/gatescheduling/common/EagerGateScheduleConfigurator.h"

namespace inet {

class INET_API ReactiveGateScheduleConfigurator : public EagerGateScheduleConfigurator
{
  protected:
    cMessage *deployTimer = nullptr;
    cMessage *protectTimer = nullptr;
    cMessage *staleFrameTimer = nullptr;
    cMessage *detectTimer = nullptr;
    simtime_t failureTime = -1;
    double lastComputationTime = 0;
    simtime_t lastDeployTime = -1;
    simtime_t staleFrameTimeout;
    long numStaleFramesDropped = 0;
    simsignal_t computationTimeSignal = -1;
    // incremental reconfiguration: end stations keep their sending phase, so flows keep their offsets
    std::map<std::string, simtime_t> previousStartOffsets;
    std::set<std::string> reroutedFlows;
    mutable std::set<std::string> rejectedFlows; // rerouted flows that cannot be placed without waiting
    simsignal_t rejectedFlowsSignal = -1;
    bool reconfiguring = false;
    cValueArray *reconfiguredConfiguration = nullptr; // owned copy of the configuration used after a failure

  protected:
    virtual void initialize(int stage) override;
    virtual void handleParameterChange(const char *name) override;
    virtual void handleMessage(cMessage *msg) override;
    virtual void extractTopology(Topology& topology) override;

    virtual void reconfigureNow();
    virtual void computeConfiguration() override;
    virtual void measureComputationRepeatedly();
    double phaseSeconds[3] = {0, 0, 0}; // topology extraction, flow input + routing, gate scheduling
    virtual double computeAndMeasure();
    virtual void deploy();
    virtual void configureStreams();
    virtual void protectStaticForwardingEntries();
    virtual void updateTalkers();
    virtual void alignGatesToGlobalCycle();
    virtual void dropStaleFrames();
    virtual void finish() override;
    virtual bool pathUsesFailedLink(const cValueArray *pathFragments) const;

    // zero-wait, cycle-aware variants of the Eager heuristic (see .cc)
    virtual Output *computeGateScheduling(const Input& input) const override;
    simtime_t findFreeGateOpenTime(const std::vector<Slot>& schedule, simtime_t gateOpenTime, simtime_t duration, simtime_t interFrameGap) const;
    virtual simtime_t computeStreamStartOffset(Input::Flow& flow, std::map<NetworkInterface *, std::vector<Slot>>& interfaceSchedules) const override;
    virtual simtime_t computeStartOffsetForPathFragments(Input::Flow& flow, std::string startNetworkNodeName, simtime_t startTime, std::map<NetworkInterface *, std::vector<Slot>>& interfaceSchedules) const override;
    virtual void addGateSchedulingForPathFragments(Input::Flow& flow, std::string startNetworkNodeName, simtime_t startTime, int index, std::map<NetworkInterface *, std::vector<Slot>>& interfaceSchedules) const override;

  public:
    virtual ~ReactiveGateScheduleConfigurator() { cancelAndDelete(deployTimer); cancelAndDelete(protectTimer); cancelAndDelete(staleFrameTimer); cancelAndDelete(detectTimer); delete reconfiguredConfiguration; }
};

} // namespace inet

#endif
