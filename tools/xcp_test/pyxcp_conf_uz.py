# pyxcp configuration for the XCP slave of the UltraZohm: the UDP gateway on
# the A53, port 5556. xcp_bench_pyxcp.py takes the board address from --ip.
c = get_config()  # noqa: F821 (provided by pyxcp/traitlets when the file is loaded)

c.Transport.layer = "ETH"
# T1 of the UltraZohm A2L: the response to a DAQ stop waits until the A53 has
# taken the DAQ data (at most 20 ms), the rest is headroom for a busy PC.
c.Transport.timeout = 5.0
c.Transport.Eth.host = "192.168.1.233"
c.Transport.Eth.port = 5556
c.Transport.Eth.protocol = "UDP"
# Windows: receive buffers kept posted for the socket (default 64). At 40k
# datagrams per second the decoding in Python falls behind for a moment now
# and then; 4096 buffers of 1472 bytes absorb that instead of the 64 KB
# socket buffer of Windows, which overflows.
c.Transport.Eth.iocp_receive_queue_depth = 4096
# The benchmark reports a refused DAQ start itself.
c.General.diagnostics_on_failure = False
