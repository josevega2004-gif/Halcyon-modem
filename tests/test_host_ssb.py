"""Host-mode data over a real transport, without a radio or sound card."""

from __future__ import annotations

import queue
import socket
import time

from halcyon.host import HostProtocol, HostServer
from halcyon.modem import Modem
from halcyon.ofdm import Phy
from halcyon.ssb_link import SsbLinkStats


class FakeTransport:
    """The small part of SsbArq the host uses, with a queue for the far end."""

    def __init__(self):
        self.modem = Modem(Phy())
        self.sent: list[bytes] = []
        self.inbox: queue.Queue = queue.Queue()
        self.started = False
        self.closed = False

    @property
    def current_mcs(self) -> int:
        return 4

    def start(self) -> None:
        self.started = True

    def close(self) -> None:
        self.closed = True

    def send(self, data: bytes) -> SsbLinkStats:
        self.sent.append(bytes(data))
        return SsbLinkStats(complete=True, bytes_sent=len(data), frames=1)

    def receive(self, timeout=None):
        try:
            return self.inbox.get(timeout=timeout)
        except queue.Empty:
            return None


class FailingTransport(FakeTransport):
    def send(self, data: bytes) -> SsbLinkStats:
        raise OSError("radio went away")


def _linked(transport=None):
    events: list[str] = []
    p = HostProtocol(sink=events.append, transport=transport)
    p.handle("MYCALL K1ABC")
    p.handle("CONNECT K1ABC W7ABC")
    return p, events


def _free_ports() -> tuple[int, int]:
    a = socket.socket()
    b = socket.socket()
    a.bind(("127.0.0.1", 0))
    b.bind(("127.0.0.1", 0))
    pa, pb = a.getsockname()[1], b.getsockname()[1]
    a.close()
    b.close()
    return pa, pb


def test_transported_bytes_go_out_without_a_local_echo():
    t = FakeTransport()
    p, events = _linked(t)
    assert p.carry(b"hello over ssb") == b""
    assert t.sent == [b"hello over ssb"]
    assert p.state.bytes_tx == len(b"hello over ssb")
    assert events.index("PTT ON") < events.index("PTT OFF")
    assert "BUFFER 0" in events


def test_transport_is_not_used_before_the_local_link_exists():
    t = FakeTransport()
    p = HostProtocol(transport=t)
    assert p.carry(b"not yet") == b""
    assert t.sent == []


def test_far_end_bytes_are_counted_and_only_delivered_while_linked():
    t = FakeTransport()
    p, _ = _linked(t)
    t.inbox.put(b"from the far end")
    assert p.receive(timeout=0.5) == b"from the far end"
    assert p.state.bytes_rx == len(b"from the far end")

    p.handle("DISCONNECT")
    t.inbox.put(b"after the link")
    assert p.receive(timeout=0.05) is None


def test_a_failed_transport_send_is_logged_and_does_not_kill_the_link():
    p, _ = _linked(FailingTransport())
    assert p.carry(b"lost") == b""
    assert p.state.linked
    assert any("transport send failed" in message for _, message in p.log)


def test_status_names_the_real_transport_and_its_profile():
    p, _ = _linked(FakeTransport())
    st = p.status()
    assert st["transport"] == "ssb"
    assert st["profile"] == "wide"
    assert st["mcs"] == 4


def test_the_server_sends_and_delivers_bytes_over_the_transport():
    t = FakeTransport()
    p = HostProtocol(transport=t)
    cp, dp = _free_ports()
    srv = HostServer(cmd_port=cp, data_port=dp, protocol=p).start()
    data = None
    try:
        assert t.started
        p.handle("CONNECT K1ABC W7ABC")
        data = socket.create_connection(("127.0.0.1", srv.data_port), timeout=5)
        data.settimeout(5)
        data.sendall(b"outbound")
        deadline = time.time() + 3
        while not t.sent and time.time() < deadline:
            time.sleep(0.01)
        assert t.sent == [b"outbound"]

        t.inbox.put(b"inbound")
        got = b""
        deadline = time.time() + 3
        while len(got) < len(b"inbound") and time.time() < deadline:
            got += data.recv(1024)
        assert got == b"inbound"
        assert p.state.bytes_rx == len(b"inbound")
    finally:
        if data is not None:
            data.close()
        srv.stop()
    assert t.closed
