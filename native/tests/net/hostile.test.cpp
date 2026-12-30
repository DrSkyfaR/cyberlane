// native/net against a client that wants to harm the server: one that never reads, never ends, never finishes what it
// began, or sends more than anybody has a use for. Whatever it does, the server holds a bounded amount for it, for a
// bounded time, and the others are served meanwhile.
#include <algorithm>
#include <string>

#include "base/test.h"
#include "net/loop.h"
#include "net/stream.h"
#include "net/websocket.h"
#include "tests/net/helpers.h"

namespace cl::net {

namespace {

/** One masked frame of a client; the mask is zero, so that the payload goes out as it is. */
std::string clientFrame(int opcode, const std::string& payload) {
  std::string frame(1, static_cast<char>(0x80 | opcode));
  frame.push_back(static_cast<char>(0x80 | payload.size()));
  return frame + std::string(4, '\0') + payload;
}

/** The payloads of the frames with this opcode in what a server sent after its handshake (short frames only). */
base::Array<std::string> serverFrames(const std::string& got, int opcode) {
  base::Array<std::string> payloads{};
  std::size_t at = got.find("\r\n\r\n") + 4;
  while (at + 2 <= got.size()) {
    const auto length = static_cast<std::size_t>(got[at + 1]);
    if ((got[at] & 0x0f) == opcode) payloads.push(got.substr(at + 2, length));
    at += 2 + length;
  }
  return payloads;
}

}  // namespace

// ---- WebSockets -------------------------------------------------------------------------------------------------------

CL_TEST("hostile: a client that never reads is dropped once too much waits for it") {
  EchoServer server;
  server.start();
  const auto raw = RawClient::open(server.http);
  test::ok(runUntil([&] { return raw->upgraded(); }, 5000), "upgraded");
  raw->reading = false;
  const auto ws = server.sockets[0];
  const std::string text(64 * 1024, 'x');
  double most = 0;
  for (int i = 0; i < 1024 && ws->readyState() == WebSocket::OPEN; i++) {
    ws->send(text);
    most = std::max(most, ws->bufferedAmount());
    runOnce(0);
  }
  test::equal(ws->readyState(), WebSocket::CLOSED);
  test::ok(most > DEFAULT_MAX_BUFFERED, "not before the limit");
  test::ok(most <= DEFAULT_MAX_BUFFERED + 64 * 1024 + 10, "never more than one frame above the limit (" + std::to_string(most) + " bytes)");
  test::ok(runUntil([&] { return server.closeCodes.length() == 1; }, 5000), "the server was told");
  test::equal(server.closeCodes[0], CLOSE_ABNORMAL);
  test::deepEqual(server.errors, base::Array<std::string>{"Too much output is waiting to be read"});
  raw->end();
}

CL_TEST("hostile: a slow client that reads in the end keeps its connection and gets everything") {
  EchoServer server;
  server.start();
  const auto raw = RawClient::open(server.http);
  test::ok(runUntil([&] { return raw->upgraded(); }, 5000), "upgraded");
  raw->reading = false;
  const auto ws = server.sockets[0];
  const std::string text(64 * 1024, 'x');
  std::size_t sent = raw->got.size();
  while (ws->bufferedAmount() < 1536.0 * 1024) {
    ws->send(text);
    sent += text.size() + 10;
    runOnce(0);
  }
  runFor(200);
  raw->reading = true;
  test::ok(runUntil([&] { return raw->got.size() == sent; }, 10000), "everything arrived");
  test::equal(ws->readyState(), WebSocket::OPEN);
  raw->end();
}

CL_TEST("hostile: many pings at once get one pong, to the latest") {
  EchoServer server;
  server.start();
  const auto raw = RawClient::open(server.http);
  test::ok(runUntil([&] { return raw->upgraded(); }, 5000), "upgraded");
  std::string pings;
  for (int i = 0; i < 10; i++) pings += clientFrame(0x9, "ping " + std::to_string(i));
  raw->send(pings);
  runFor(100);
  test::deepEqual(serverFrames(raw->got, 0xA), base::Array<std::string>{"ping 9"});
  raw->send(clientFrame(0x9, "once more"));
  test::ok(runUntil([&] { return serverFrames(raw->got, 0xA).length() == 2; }, 5000), "the next one is answered as well");
  test::equal(server.sockets[0]->readyState(), WebSocket::OPEN);
  raw->end();
}

CL_TEST("hostile: a flood of pings or pongs whose sender reads is closed with 1008") {
  for (const int opcode : {0x9, 0xA}) {
    EchoServer server;
    server.start();
    const auto raw = RawClient::open(server.http);
    test::ok(runUntil([&] { return raw->upgraded(); }, 5000), "upgraded");
    std::string block;
    for (int i = 0; i < 1000; i++) block += clientFrame(opcode, "");
    raw->send(block);
    test::ok(runUntil([&] { return server.closeCodes.length() == 1; }, 2000), "closed");
    test::ok(serverFrames(raw->got, 0xA).length() <= 1, "no flood of answers");
    test::deepEqual(serverFrames(raw->got, 0x8), base::Array<std::string>{std::string("\x03\xf0", 2)});
    test::deepEqual(server.errors, base::Array<std::string>{"Too many control frames"});
  }
}

CL_TEST("hostile: only the pong to the latest ping counts, and only once") {
  EchoServer server;
  server.start();
  const auto raw = RawClient::open(server.http);
  test::ok(runUntil([&] { return raw->upgraded(); }, 5000), "upgraded");
  raw->send(clientFrame(0xA, "") + clientFrame(0xA, "alive"));
  runFor(50);
  test::equal(server.pongs, 0.0, "nobody asked");
  server.sockets[0]->ping();
  test::ok(runUntil([&] { return serverFrames(raw->got, 0x9).length() == 1; }, 5000), "pinged");
  const std::string payload = serverFrames(raw->got, 0x9)[0];
  test::ok(payload.size() >= 8, "a payload nobody can guess");
  raw->send(clientFrame(0xA, "") + clientFrame(0xA, std::string(payload.size(), '\0')));
  runFor(50);
  test::equal(server.pongs, 0.0, "not the ping's payload");
  raw->send(clientFrame(0xA, payload) + clientFrame(0xA, payload));
  test::ok(runUntil([&] { return server.pongs > 0; }, 5000), "the answer counts");
  runFor(50);
  test::equal(server.pongs, 1.0);
  server.sockets[0]->ping();
  test::ok(runUntil([&] { return serverFrames(raw->got, 0x9).length() == 2; }, 5000), "pinged again");
  test::notEqual(serverFrames(raw->got, 0x9)[1], payload);
  raw->end();
}

CL_TEST("hostile: after a policy close no message arrives any more, and a client that stays is dropped") {
  EchoServer server;
  server.start();
  const auto raw = RawClient::open(server.http);
  raw->holding = true;
  test::ok(runUntil([&] { return raw->upgraded(); }, 5000), "upgraded");
  raw->send(clientFrame(0x1, "close-1008") + emptyFrames(100));
  const double start = now();
  const auto pump = setInterval([raw] { raw->send(emptyFrames(100)); }, 10);
  test::ok(runUntil([&] { return server.closeCodes.length() == 1; }, detail::Stream::LINGER_TIMEOUT + 2000), "dropped");
  clearInterval(pump);
  test::ok(now() - start >= detail::Stream::LINGER_TIMEOUT - 100, "it had time to read the close frame");
  test::equal(server.empties, 0.0);
  test::deepEqual(serverFrames(raw->got, 0x8), base::Array<std::string>{std::string("\x03\xf0", 2) + "rate limit"});
  raw->end();
}

CL_TEST("hostile: a client closed by policy sees code and reason") {
  EchoServer server;
  server.start();
  Client c(server.url());
  test::ok(runUntil([&] { return c.opened; }, 5000), "opened");
  c.ws->send("close-1008");
  test::ok(runUntil([&] { return c.closed && server.closeCodes.length() == 1; }, 2000), "closed on both ends");
  test::equal(c.code, CLOSE_POLICY);
  test::equal(c.reason, std::string("rate limit"));
}

}  // namespace cl::net
