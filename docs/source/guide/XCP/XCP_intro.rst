================
XCP Introduction
================

.. _xcp_intro:


XCP (Universal Measurement and Calibration Protocol)
----------------------------------------------------

The **Universal Measurement and Calibration Protocol (XCP)** is an **ASAM** standardized communication protocol for measurement, calibration, and parameterization of embedded systems. It provides standardized access to internal variables and parameters of an application without requiring application-specific communication interfaces. Instead, memory objects are described by an A2L file and accessed based on their memory addresses.

A key feature of XCP is the separation of the protocol layer from the transport layer. This allows the same XCP protocol stack to operate over different communication interfaces, including CAN, Ethernet (UDP/TCP), USB, and SPI. XCP follows a master-slave architecture, where a measurement and calibration tool (master) communicates with the target device (slave).

The UltraZohm integrates the open-source implementation **XCPlite** (reference: https://github.com/vectorgrp/XCPlite), which provides an XCP-over-Ethernet server for high-performance measurement and calibration. XCPlite enables external XCP master tools to access measurement variables, calibrate parameters, and exchange data with the running application.

On the UltraZohm the XCPlite protocol engine runs on the R5, next to the control algorithm, and the A53 forwards the XCP frames to Ethernet (UDP). Every global and every ``static`` variable of the R5 application can therefore be measured and calibrated by its address, without changing the code. XCP is an alternative to the JavaScope and is selected at compile time.

- :doc:`XCP_usage` shows how to switch from the JavaScope to XCP, test the connection and get an A2L file.
- :doc:`XCP_architecture` explains the implementation with block diagrams.
- :doc:`XCP_diagnostics` lists the counters and typical problems.
- :doc:`XCP_testing` is the check list for testing XCP on the hardware.
- :doc:`XCP_performance` collects the measured throughput, run times and latencies, and the open points.
- :doc:`CANape` is a step-by-step tutorial for the A2L file and the CANape project.

There are several XCP master tools available:

- CANape (Vector) - industry standard
- INCA (ETAS)
- ControlDesk (dSPACE)
- PCAN-Explorer (PEAK-System)
- OpenXCP / pyXCP (Open Source)
- MATLAB / Simulink (MathWorks)

More documentation about the XCP protocol layer can be found in the free available reference book "XCP – The Standard Protocol for ECU Development" (PDF) from Vector:

https://www.vector.com/int/en/download/reference-book-xcp-the-standard-protocol-for-ecu-development-pdf/
