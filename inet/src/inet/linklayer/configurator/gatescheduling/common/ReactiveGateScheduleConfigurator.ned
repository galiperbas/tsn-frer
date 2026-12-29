//
// SPDX-License-Identifier: LGPL-3.0-or-later
//
package inet.linklayer.configurator.gatescheduling.common;

//
// A minimal centralized network controller (CNC) model for reactive TSN recovery.
//
// It extends ~EagerGateScheduleConfigurator: for every configured flow it computes
// the shortest path (links whose channel is disabled are excluded), the Qbv gate
// control lists, and the stream forwarding (single tree per flow, no replication)
// which it hands over to the ~StreamRedundancyConfigurator.
//
// Reconfiguration is triggered at runtime by changing the 'reconfigure' parameter
// (e.g. from ~ScenarioManager right after a link failure). The new routes and
// schedules are computed immediately, and the wall-clock time this computation
// actually takes on the simulating machine is measured. The result is deployed
// to the network only after the same amount of simulation time has elapsed, so
// the real computation cost becomes visible as an outage in the simulated network.
//
simple ReactiveGateScheduleConfigurator extends EagerGateScheduleConfigurator
{
    parameters:
        @class(ReactiveGateScheduleConfigurator);
        string streamRedundancyConfiguratorModule = default("^.streamRedundancyConfigurator");
        int reconfigure @mutable = default(0); // change this value at the instant of a failure to trigger a reconfiguration
        int timingRepetitions = default(1); // >1: after a failure the computation is repeated this many times to report its wall-clock distribution (the deployment still uses the first, cold measurement)
        double failureDetectionTime @unit(s) = default(0s); // time until the CNC learns about the failure (0 = ideal, instant)
        bool deployAfterMeasuredComputationTime = default(true); // if false, the new configuration is deployed instantly
        bool rephaseTalkers = default(true); // rerouted flows may get a new transmit offset (talker reconfigured by the CNC)
        double staleFrameTimeout @unit(s) = default(0s); // after a reconfiguration, queued frames older than this are discarded (0 = off)
        @signal[computationTime](type=double);
        @signal[rejectedFlows](type=double);
        @statistic[rejectedFlows](title="flows rejected at reconfiguration"; record=vector,last; interpolationmode=none);
        @statistic[computationTime](title="CNC computation time (wall-clock)"; record=vector,last; unit=s; interpolationmode=none);
}
