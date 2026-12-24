/** Offline RTSP negotiation and socket progression checks. Run with and without AURORA_SUNSHINE_HOST. */
#include <cassert>
#include <map>
#include <string>

#include "src/rtsp.h"

int main() {
  using batch = rtsp_stream::rtsp_batch_t;
  using args = std::multimap<std::string, std::string>;
  const args opt_in {{"auroraBatch", "1"}, {"corever", "1"}};
  assert(!batch::requested(opt_in, false));
  assert(!batch::requested(args {}, true));
  assert(!batch::requested(args {{"aurorabatch", "1"}}, true));
  assert(!batch::requested(args {{"auroraBatch", "1"}, {"auroraBatch", "1"}}, true));
  for (auto value : {"", "0", "01", "1 ", "true", "2"}) {
    assert(!batch::requested(args {{"auroraBatch", value}}, true));
  }
  assert(batch::suffix(false).empty());
#ifdef AURORA_SUNSHINE_HOST
  assert(batch::suffix(batch::requested(opt_in, true)) == "?auroraBatch=1");
#else
  assert(batch::suffix(batch::requested(opt_in, true)).empty());
#endif

  batch connection;
  assert(!connection.accepts("PLAY", "/"));
  assert(connection.accepts("OPTIONS", "*") && connection.advance(true));
  assert(connection.accepts("DESCRIBE", "/") && connection.advance(true));
  assert(!connection.accepts("SETUP", "streamid=video/0/0"));
  assert(!connection.accepts("SETUP", "bad"));
  assert(connection.accepts("SETUP", "streamid=audio/0/0") && connection.advance(true));
  assert(connection.accepts("SETUP", "streamid=video/0/0") && connection.advance(true));
  assert(connection.accepts("SETUP", "streamid=control/13/0") && connection.advance(true));

  // Both the fifth response and a successful ANNOUNCE must rearm the same socket.
  assert(connection.accepts("ANNOUNCE", "streamid=control/13/0"));
  auto rejected = connection;
  assert(!rejected.advance(false));
  assert(!rejected.accepts("PLAY", "/"));
  assert(connection.advance(true));
  assert(connection.accepts("PLAY", "/") && !connection.advance(true));
  assert(!connection.accepts("PLAY", "/"));
}
