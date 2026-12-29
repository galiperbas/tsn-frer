package inet.showcases.tsn.framereplication.avionics;

import inet.common.scenario.ScenarioManager;
import inet.networks.base.TsnNetworkBase;
import inet.node.ethernet.EthernetLink;
import inet.node.tsn.TsnDevice;
import inet.node.tsn.TsnSwitch;

// ECRTS 2025 Industrial Challenge (Thales avionics TSN): 5 switches, 15 end stations, 1 Gbps
// + camera -> monitor video stream added for this project
network AvionicsNetwork extends TsnNetworkBase
{
    submodules:
        scenarioManager: ScenarioManager { @display("p=100,500;is=s"); }
        SW1: TsnSwitch { @display("p=500,300"); }
        SW2: TsnSwitch { @display("p=300,150"); }
        SW3: TsnSwitch { @display("p=300,450"); }
        SW4: TsnSwitch { @display("p=700,450"); }
        SW5: TsnSwitch { @display("p=700,150"); }
        ES01: TsnDevice { @display("p=950,80"); }
        ES02: TsnDevice { @display("p=1070,80"); }
        ES03: TsnDevice { @display("p=1190,80"); }
        ES04: TsnDevice { @display("p=950,140"); }
        ES05: TsnDevice { @display("p=1070,140"); }
        ES06: TsnDevice { @display("p=1190,140"); }
        ES07: TsnDevice { @display("p=950,200"); }
        ES08: TsnDevice { @display("p=1070,200"); }
        ES09: TsnDevice { @display("p=1190,200"); }
        ES10: TsnDevice { @display("p=950,260"); }
        ES11: TsnDevice { @display("p=1070,260"); }
        ES12: TsnDevice { @display("p=1190,260"); }
        ES13: TsnDevice { @display("p=950,320"); }
        ES14: TsnDevice { @display("p=1070,320"); }
        ES15: TsnDevice { @display("p=1190,320"); }
        camera: TsnDevice { @display("p=100,150;i=device/webcam"); }
        monitor: TsnDevice { @display("p=900,600;i=device/screen"); }
    connections:
        ES01.ethg++ <--> EthernetLink <--> SW2.ethg++;
        ES02.ethg++ <--> EthernetLink <--> SW1.ethg++;
        ES03.ethg++ <--> EthernetLink <--> SW2.ethg++;
        ES04.ethg++ <--> EthernetLink <--> SW3.ethg++;
        ES05.ethg++ <--> EthernetLink <--> SW2.ethg++;
        ES06.ethg++ <--> EthernetLink <--> SW3.ethg++;
        ES07.ethg++ <--> EthernetLink <--> SW3.ethg++;
        ES08.ethg++ <--> EthernetLink <--> SW5.ethg++;
        ES09.ethg++ <--> EthernetLink <--> SW4.ethg++;
        ES10.ethg++ <--> EthernetLink <--> SW1.ethg++;
        ES11.ethg++ <--> EthernetLink <--> SW2.ethg++;
        ES12.ethg++ <--> EthernetLink <--> SW5.ethg++;
        ES13.ethg++ <--> EthernetLink <--> SW4.ethg++;
        ES14.ethg++ <--> EthernetLink <--> SW5.ethg++;
        ES15.ethg++ <--> EthernetLink <--> SW4.ethg++;
        SW1.ethg++ <--> EthernetLink <--> SW2.ethg++;
        SW1.ethg++ <--> EthernetLink <--> SW3.ethg++;
        SW1.ethg++ <--> EthernetLink <--> SW4.ethg++;
        SW1.ethg++ <--> EthernetLink <--> SW5.ethg++;
        SW2.ethg++ <--> EthernetLink <--> SW3.ethg++;
        SW2.ethg++ <--> EthernetLink <--> SW5.ethg++;
        SW2.ethg++ <--> EthernetLink <--> camera.ethg++;
        SW3.ethg++ <--> EthernetLink <--> SW4.ethg++;
        SW4.ethg++ <--> EthernetLink <--> SW5.ethg++;
        SW4.ethg++ <--> EthernetLink <--> monitor.ethg++;
}
