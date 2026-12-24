/* SPDX-License-Identifier: LicenseRef-MITNC-1.0 */
/* Actual libc Net2 bridge; only the authenticated IPC/FD boundary is injected. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include "xos_file_runtime.h"
#include "xos_net2_socket.h"
#include "xos_net2_wire.h"

static struct xos_net2_message request;
static xos_u64 now = 100000000, ready_after, next_handle = 17, last_handle;
static xos_u64 pipe_read_after, pipe_write_after, pipe_close_after, move_fd_after;
static unsigned int route_for_fd[32], leases, calls[22], closes;
static int old_server, malformed, move_fd_on_sleep, no_reply, legacy_kernel;
static int connect_interleave, corrupt_send, datagram_bytes = -1;
static unsigned int open_transport;
static xos_u64 status_handle, sent_handle;
static int page_mode, freeze_page, nonblocking, pending_connect, closed_read, closed_write;
static int release_error, move_fd_on_reply, current_busy, busy_after_reply;
static unsigned int acquire_busy;
static unsigned int release_attempts, name_connections;
static xos_u64 consent_id, consent_receipt, next_consent_id = 1;
static int consent_busy, drop_bind_reply, wrong_binding;
static unsigned int finish_failures, finish_attempts, authorize_attempts;
static unsigned int held_handle_credits;
static xos_u64 consent_buffer;
static int server_bound;
static struct xos_net2_readiness_page shared_page;
static struct xos_net2_readiness_snapshot model_readiness (void)
{
  struct xos_net2_readiness_snapshot snapshot = { .generation = 1 };
  if (!closed_write && !pending_connect) { snapshot.events |= xos_net2_ready_write; snapshot.writable_bytes = 71; }
  if (closed_write) snapshot.events |= xos_net2_ready_write_closed;
  if (pending_connect) snapshot.events |= xos_net2_ready_connecting;
  if (ready_after && now >= ready_after) { snapshot.events |= xos_net2_ready_read; snapshot.readable_bytes = 13; }
  if (closed_read) { snapshot.events |= xos_net2_ready_read | xos_net2_ready_eof | xos_net2_ready_read_closed; snapshot.readable_bytes = 0; }
  if (malformed) snapshot.reserved = 1;
  return snapshot;
}
static void publish_page (void)
{
  if (!page_mode || freeze_page) return;
  shared_page.sequence += 2; shared_page.revision = 1; shared_page.session_generation = 13;
  shared_page.sampled_ns = now; shared_page.count = 0;
  for (xos_u64 handle = 17; handle < next_handle; ++handle)
    shared_page.records[shared_page.count++] = (struct xos_net2_readiness_record) { .handle = handle, .ready = model_readiness () };
}
static int advance_page_on_peer;

long __xos_wait_word (xos_u32 *address, xos_u32 value, xos_u64 deadline)
{ (void) address; (void) value; now = deadline; return -13; }
long __xos_wake_word (xos_u32 *address, xos_u32 count)
{ (void) address; (void) count; return 0; }
long __xos_file_lease_acquire (int fd, int access, struct xos_file_lease *lease)
{
  (void) access;
  if (fd != 3 && fd != 4 && fd != 5 && fd != 6 && fd != 7 && fd != 10 && fd != 1) return -EBADF;
  *lease = (struct xos_file_lease) { .object = fd, .kind = fd == 10 ? xos_file_kind_file
    : fd == 6 ? xos_file_kind_pipe_read : fd == 7 ? xos_file_kind_pipe_write
    : fd == 1 ? xos_file_kind_kernel : xos_file_kind_socket, .handle = route_for_fd[fd], .flags = nonblocking ? O_NONBLOCK : 0 };
  ++leases; return 0;
}
long __xos_file_lease_release (struct xos_file_lease *lease)
{ assert (leases && lease->object >= 0); --leases; lease->object = -1; return 0; }
long __xos_file_poll_lease_acquire (int fd, struct xos_file_lease *lease)
{
  if (fd == 3 && acquire_busy) { --acquire_busy; return -EAGAIN; }
  return __xos_file_lease_acquire (fd, -1, lease);
}
long __xos_file_poll_lease_current (int fd, const struct xos_file_lease *lease)
{
  if (current_busy) { --current_busy; return -EAGAIN; }
  return route_for_fd[fd] == lease->handle ? 0 : -EBADF;
}
void __xos_file_poll_lease_release (struct xos_file_lease *lease)
{ (void) __xos_file_lease_release (lease); }
long __xos_file_test_trap (xos_u64 number, xos_u64 first, xos_u64 second, xos_u64 third)
{
  if (number == 54)
    {
      if (first != 61 && first != 62) return -18;
      struct pipe_snapshot { xos_u32 version, size, readable, writable, flags, reserved; xos_u64 reserved2; };
      struct pipe_snapshot *snapshot = (void *) third;
      assert (second == (1ULL << 63) && snapshot->version == 1 && snapshot->size == sizeof (*snapshot));
      snapshot->flags = first == 61 ? 1 : 2;
      snapshot->readable = pipe_read_after && now >= pipe_read_after ? 1 : 0;
      snapshot->writable = pipe_write_after && now >= pipe_write_after ? 1 : 0;
      if (pipe_close_after && now >= pipe_close_after) snapshot->flags |= 4;
      return 0;
    }
  if (number == 46) { publish_page (); return now; }
  if (number == 88)
    {
      if (first == 21) { struct xos_net2_grant_map *map = (void *) second; assert (map->handle == 991 && map->access == 1); map->address = (xos_u64) &shared_page; map->map_id = 3; map->length = 4096; return 0; }
      if (first == 24)
        {
          const struct xos_net2_grant_close *release = (void *) second;
          if (release->handle == 990) { assert (held_handle_credits); --held_handle_credits; return 0; }
          assert (release->handle == 991); ++release_attempts; return release_error;
        }
      if (first == 25)
        {
          struct xos_net2_delegation_authorize *permit = (void *) second;
          assert (permit->version == 1 && permit->size == sizeof (*permit) && !third);
          if (!permit->mode)
            {
              ++authorize_attempts;
              if (consent_busy) return -114;
              assert (!consent_id && permit->source_pid == 42 && permit->object_kind == 4 && permit->rights == 1);
              consent_buffer = second;
              permit->authorization_id = consent_id = next_consent_id++; consent_receipt = 0; return 0;
            }
          assert (permit->mode == 1 && second == consent_buffer && !permit->source_pid &&
                  !permit->source_handle && !permit->badge && !permit->object_kind &&
                  !permit->rights && !permit->handle_out);
          ++finish_attempts;
          if (permit->authorization_id != consent_id) return -111;
          if (finish_failures) { --finish_failures; return -113; }
          permit->handle_out = consent_receipt; consent_id = consent_receipt = 0; return 0;
        }
    }
  if (number == 47)
    {
      assert (first > now); now = first;
      if (connect_interleave)
        {
          const int mode = connect_interleave; connect_interleave = 0;
          assert (leases == 1); /* The original connect pins its description. */
          if (mode == 1 || mode == 2)
            {
              assert (__xos_net2_stream_fd (5, (void *) "x", 1, 1) == 1);
              assert (__xos_net2_connect_fd (4, 0x0a000202, 9) == -EALREADY);
              if (mode == 2) route_for_fd[3] = route_for_fd[5];
            }
          else if (mode == 3)
            {
              corrupt_send = 1;
              assert (__xos_net2_stream_fd (5, (void *) "x", 1, 1) == -EIO);
              corrupt_send = 0;
              __xos_net2_retire (route_for_fd[5]); __xos_net2_reap ();
              route_for_fd[5] = __xos_net2_alloc ();
              pending_connect = 0;
              assert (__xos_net2_connect_fd (5, 0x0a000202, 9) == 0);
            }
          else if (mode == 4) now += 30000000000ULL;
          else assert (!"unknown connect interleaving");
          pending_connect = 0;
          assert (leases == 1);
        }
      if (move_fd_on_sleep) { route_for_fd[3] = route_for_fd[5]; move_fd_on_sleep = 0; }
      return 0;
    }
  if (number == 86) { ++name_connections; server_bound = 0; xos_u32 *pair = (xos_u32 *) third; pair[0] = 11; pair[1] = 12; return 0; }
  if (number == 85)
    {
      assert (second == 5 || second == 6);
      if (legacy_kernel) return -2;
      if (second == 5 && (no_reply || (drop_bind_reply && request.action == xos_net2_readiness_bind)))
        {
          now = third;
          if (move_fd_after && now >= move_fd_after)
            { route_for_fd[3] = route_for_fd[5]; move_fd_after = 0; }
          return -13;
        }
      return 0;
    }
  if (number == 84)
    {
      if (first == 2) {
        if (advance_page_on_peer) { advance_page_on_peer = 0; ++now; publish_page (); }
        *(xos_u64 *) third = 42; return 0;
      }
      if (first == 3) { ++closes; server_bound = 0; return 0; }
    }
  if (number == 4)
    {
      assert (first == 11 && third <= sizeof (request));
      memcpy (&request, (const void *) second, third);
      if (request.action == xos_net2_readiness_bind && page_mode && !server_bound && held_handle_credits < 8)
        { assert (consent_id); consent_receipt = 991; server_bound = 1; }
      assert (request.action < 22); ++calls[request.action]; return 0;
    }
  if (number == 5)
    {
      assert (first == 12 && third == sizeof (request));
      if (no_reply || (drop_bind_reply && request.action == xos_net2_readiness_bind)) return -3;
      struct xos_net2_message *reply = (void *) second;
      *reply = (struct xos_net2_message) { .version = 2, .action = request.action,
        .sequence = request.sequence, .object = request.object };
      if (request.action == xos_net2_open || request.action == xos_net2_open_endpoint) { open_transport = request.transport; reply->object = next_handle++; reply->flags = pending_connect ? xos_net2_connecting : xos_net2_connected; }
      else if (request.action == xos_net2_status)
        { status_handle = request.object; reply->flags = pending_connect ? xos_net2_connecting : xos_net2_connected; }
      else if (request.action == xos_net2_capabilities)
        {
          if (old_server) reply->result = xos_net2_unsupported;
          else
            {
              const struct xos_net2_capability_snapshot snapshot = { request.flags == 2 ? 3 : request.flags ? 2 : 1,
                (page_mode && request.flags ? 15 : 3) | (request.flags == 2 ? 16 : 0), 0 };
              memcpy (reply->data, &snapshot, sizeof (snapshot)); reply->length = sizeof (snapshot);
            }
        }
      else if (request.action == xos_net2_readiness)
        {
          last_handle = request.object;
          if (move_fd_on_reply) { route_for_fd[3] = route_for_fd[5]; move_fd_on_reply = 0; }
          if (busy_after_reply) { current_busy = busy_after_reply; busy_after_reply = 0; }
          struct xos_net2_readiness_snapshot snapshot = model_readiness ();
          snapshot.events &= 63;
          memcpy (reply->data, &snapshot, sizeof (snapshot)); reply->length = sizeof (snapshot);
        }
      else if (request.action == xos_net2_readiness_bind)
        {
          assert (page_mode);
          if (!server_bound) reply->result = xos_net2_resources;
          else
            {
              const struct xos_net2_readiness_binding binding = { 1, 4096, wrong_binding ? 992 : 991, 13, 0 };
              memcpy (reply->data, &binding, sizeof (binding)); reply->length = sizeof (binding);
            }
        }
      else if (request.action == xos_net2_shutdown_read) closed_read = 1;
      else if (request.action == xos_net2_shutdown_write) closed_write = 1;
      else if (request.action == xos_net2_receive)
        {
          if (datagram_bytes < 0) reply->result = xos_net2_again;
          else {
            assert (request.flags == xos_net2_payload_bytes);
            reply->length = (xos_u32) datagram_bytes;
            for (int i = 0; i < datagram_bytes; ++i) reply->data[i] = (unsigned char) (i * 37 + 11);
            datagram_bytes = -1;
          }
        }
      else if (request.action == xos_net2_send)
        { sent_handle = request.object; reply->result = request.length; if (corrupt_send) reply->flags = 1; }
      return 64 + reply->length;
    }
  assert (!"unexpected trap"); return -1;
}
static void reset_fixture (void)
{
  __xos_net2_after_fork (); memset (calls, 0, sizeof (calls));
  now = 100000000; next_handle = 17; ready_after = 0; leases = closes = 0;
  pipe_read_after = pipe_write_after = pipe_close_after = move_fd_after = 0;
  old_server = malformed = move_fd_on_sleep = no_reply = legacy_kernel = 0;
  connect_interleave = corrupt_send = 0; status_handle = sent_handle = 0;
  datagram_bytes = -1; open_transport = 0;
  page_mode = freeze_page = nonblocking = pending_connect = closed_read = closed_write = 0;
  release_error = move_fd_on_reply = current_busy = busy_after_reply = 0;
  acquire_busy = 0;
  release_attempts = name_connections = 0;
  consent_id = consent_receipt = 0; consent_busy = drop_bind_reply = wrong_binding = 0;
  finish_failures = finish_attempts = authorize_attempts = 0; consent_buffer = 0; server_bound = 0;
  held_handle_credits = 0;
  shared_page = (struct xos_net2_readiness_page) { 0 };
  route_for_fd[3] = route_for_fd[4] = __xos_net2_alloc ();
  route_for_fd[5] = __xos_net2_alloc ();
  route_for_fd[6] = 61; route_for_fd[7] = 62;
}
int main (void)
{
  assert (setenv ("XOS_NET_SERVICE_PID", "42", 1) == 0); reset_fixture ();
  struct pollfd item = { .fd = 3, .events = POLLIN };
  assert (__xos_net2_poll (&item, 1, 0) == 1 && item.revents == POLLHUP && !leases);
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  item.events = POLLOUT;
  assert (__xos_net2_poll (&item, 1, 0) == -EOPNOTSUPP && !leases);
  assert (__xos_net2_poll (&item, 1, 5) == 1 && item.revents == POLLOUT && !leases);
  item.events = POLLIN;
  assert (__xos_net2_poll (&item, 1, 2) == 0 && !item.revents);
  xos_u64 began = now;
  assert (__xos_net2_poll (&item, 1, 20) == 0 && now == began + 20000000 && !leases);
  assert (calls[xos_net2_capabilities] == 1);
  ready_after = now + 5000000;
  assert (__xos_net2_poll (&item, 1, 20) == 1 && item.revents == POLLIN && now == ready_after);
  assert (__xos_net2_shutdown_fd (4, SHUT_WR) == 0 && __xos_net2_shutdown_fd (3, SHUT_WR) == 0);
  assert (calls[xos_net2_shutdown_write] == 1);
  assert (__xos_net2_stream_fd (3, (void *) "x", 1, 1) == -EPIPE && !leases);
  assert (__xos_net2_shutdown_fd (3, SHUT_RD) == -EOPNOTSUPP);
  assert (__xos_net2_poll (NULL, 1, 0) == -EFAULT);
  assert (__xos_net2_poll (&item, 33, 0) == -EINVAL);
  item.fd = 10; item.events = POLLIN | POLLOUT;
  assert (__xos_net2_poll (&item, 1, 0) == 1 && item.revents == (POLLIN | POLLOUT));
  item.fd = 1;
  assert (__xos_net2_poll (&item, 1, 0) == -EOPNOTSUPP && !leases);
  item.fd = 99;
  assert (__xos_net2_poll (&item, 1, 0) == 1 && item.revents == POLLNVAL);

  reset_fixture ();
  struct pollfd busy_first[] = { { .fd = 3, .events = POLLIN }, { .fd = 10, .events = POLLIN } };
  began = now;
  acquire_busy = 100;
  assert (__xos_net2_poll (busy_first, 2, 0) == 1 && !busy_first[0].revents
          && busy_first[1].revents == POLLIN && now == began && !leases);
  assert (__xos_net2_poll (busy_first, 2, 20) == 1 && !busy_first[0].revents
          && busy_first[1].revents == POLLIN && now == began && !leases);
  busy_first[1].fd = 99;
  assert (__xos_net2_poll (busy_first, 2, 20) == 1 && !busy_first[0].revents
          && busy_first[1].revents == POLLNVAL && now == began && !leases);
  assert (__xos_net2_poll (busy_first, 1, 0) == -EAGAIN && !busy_first[0].revents
          && now == began && !leases);
  assert (__xos_net2_poll (busy_first, 1, 20) == 0 && !busy_first[0].revents
          && now == began + 20000000 && !leases);
  acquire_busy = 1;
  began = now;
  assert (__xos_net2_poll (busy_first, 1, 20) == 1 && busy_first[0].revents == POLLHUP
          && now == began + 1000000 && !leases);

  /* Mixed waits must revisit every source while a socket query is pending. */
  reset_fixture ();
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  no_reply = 1; began = now; pipe_read_after = now + 3000000;
  struct pollfd arriving[2] = { { .fd = 3, .events = POLLIN }, { .fd = 6, .events = POLLIN } };
  assert (__xos_net2_poll (arriving, 2, 20) == 1 && !arriving[0].revents
          && arriving[1].revents == POLLIN && now == pipe_read_after && !leases && !closes);
  assert (calls[xos_net2_capabilities] == 1 && calls[xos_net2_readiness] == 1);

  reset_fixture ();
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  item = (struct pollfd) { .fd = 3, .events = POLLOUT };
  assert (__xos_net2_poll (&item, 1, 20) == 1);
  no_reply = 1; pipe_read_after = now + 3000000;
  const unsigned int before_readiness = calls[xos_net2_readiness];
  assert (__xos_net2_poll (arriving, 2, -1) == 1 && !arriving[0].revents
          && arriving[1].revents == POLLIN && now == pipe_read_after && !leases && !closes);
  assert (calls[xos_net2_readiness] == before_readiness + 1);
  no_reply = 0; ready_after = now; item.events = POLLIN;
  assert (__xos_net2_poll (&item, 1, 20) == 1 && item.revents == POLLIN && !leases);
  assert (calls[xos_net2_readiness] == before_readiness + 1); /* Consume the retained reply once. */

  reset_fixture ();
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  no_reply = 1; pipe_write_after = now + 2000000;
  arriving[1] = (struct pollfd) { .fd = 7, .events = POLLOUT };
  assert (__xos_net2_poll (arriving, 2, 20) == 1 && !arriving[0].revents
          && arriving[1].revents == POLLOUT && now == pipe_write_after && !leases);

  reset_fixture ();
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  no_reply = 1; pipe_close_after = now + 2000000;
  arriving[1] = (struct pollfd) { .fd = 6, .events = POLLIN };
  assert (__xos_net2_poll (arriving, 2, 20) == 1 && !arriving[0].revents
          && arriving[1].revents == (POLLIN | POLLHUP) && now == pipe_close_after && !leases);

  reset_fixture ();
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  assert (__xos_net2_connect_fd (5, 0x0a000202, 9) == 0);
  no_reply = 1; began = now; move_fd_after = now + 2000000;
  assert (__xos_net2_poll (arriving, 2, -1) == 1 && arriving[0].revents == POLLNVAL
          && !arriving[1].revents && now == began + 2000000 && !leases && !closes);
  assert (calls[xos_net2_capabilities] == 1 && calls[xos_net2_readiness] == 1);

  reset_fixture ();
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  no_reply = 1; began = now;
  assert (__xos_net2_poll (arriving, 2, 5) == 0 && !arriving[0].revents && !arriving[1].revents
          && now == began + 5000000 && !leases && !closes);
  assert (calls[xos_net2_capabilities] == 1 && calls[xos_net2_readiness] == 1); /* No replay or deadline extension. */

  reset_fixture (); legacy_kernel = 1;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  item = (struct pollfd) { .fd = 3, .events = POLLIN };
  assert (__xos_net2_poll (&item, 1, 20) == -EOPNOTSUPP && !leases && !closes);
  assert (__xos_net2_shutdown_fd (3, SHUT_WR) == -EOPNOTSUPP && !calls[xos_net2_capabilities]);
  assert (__xos_net2_stream_fd (3, (void *) "x", 1, 1) == 1);

  reset_fixture (); old_server = 1;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  item = (struct pollfd) { .fd = 3, .events = POLLIN };
  assert (__xos_net2_poll (&item, 1, 5) == -EOPNOTSUPP && !leases);
  assert (__xos_net2_shutdown_fd (3, SHUT_WR) == -EOPNOTSUPP);
  assert (__xos_net2_stream_fd (3, (void *) "x", 1, 1) == 1 && !closes);

  reset_fixture ();
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  assert (__xos_net2_connect_fd (5, 0x0a000202, 9) == 0);
  ready_after = now + 3000000; move_fd_on_sleep = 1;
  assert (__xos_net2_poll (&item, 1, 20) == 1 && item.revents == POLLNVAL && last_handle == 17 && !leases);
  assert (route_for_fd[3] == route_for_fd[5]); // In-flight description stayed on the old connection.
  malformed = 1;
  assert (__xos_net2_poll (&item, 1, 5) == -EIO && closes == 2 && !leases);
  assert (__xos_net2_poll (&item, 1, 0) == 1 && item.revents == (POLLERR | POLLHUP));
  reset_fixture ();
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  no_reply = 1; began = now;
  item = (struct pollfd) { .fd = 3, .events = POLLOUT };
  assert (__xos_net2_poll (&item, 1, 20) == 0 && now == began + 20000000 && !closes && !leases);
  assert (calls[xos_net2_capabilities] == 1);
  struct pollfd mixed[2] = { { .fd = 3, .events = POLLOUT }, { .fd = 99, .events = POLLIN } };
  began = now;
  assert (__xos_net2_poll (mixed, 2, 20) == 1 && mixed[1].revents == POLLNVAL && !leases && now == began);
  mixed[1].fd = 10;
  assert (__xos_net2_poll (mixed, 2, 20) == 1 && mixed[1].revents == POLLIN && now == began);
  no_reply = 0;
  assert (__xos_net2_poll (&item, 1, 20) == 1 && item.revents == POLLOUT && !closes);
  assert (calls[xos_net2_capabilities] == 1); // Capability negotiated only once.
  no_reply = 1; began = now;
  assert (__xos_net2_poll (&item, 1, 20) == 0 && now == began + 20000000 && !closes);
  unsigned int queries = calls[xos_net2_readiness]; no_reply = 0;
  assert (__xos_net2_poll (&item, 1, 20) == 1 && calls[xos_net2_readiness] == queries && !leases);
  reset_fixture ();
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  assert (__xos_net2_connect_fd (5, 0x0a000202, 9) == 0);
  move_fd_on_reply = 1; ready_after = now;
  item = (struct pollfd) { .fd = 3, .events = POLLIN };
  assert (__xos_net2_poll (&item, 1, 20) == 1 && item.revents == POLLNVAL && last_handle == 17 && !leases);
  reset_fixture ();
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  assert (__xos_net2_connect_fd (5, 0x0a000202, 9) == 0);
  current_busy = 2; move_fd_on_sleep = 1;
  assert (__xos_net2_poll (&item, 1, 20) == 1 && item.revents == POLLNVAL && !leases);
  reset_fixture ();
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  assert (__xos_net2_connect_fd (5, 0x0a000202, 9) == 0);
  move_fd_on_reply = 1; busy_after_reply = 1; ready_after = now;
  assert (__xos_net2_poll (&item, 1, 20) == 1 && item.revents == POLLNVAL && !leases);
  reset_fixture (); page_mode = 1;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  item = (struct pollfd) { .fd = 3, .events = POLLOUT };
  current_busy = 1;
  assert (__xos_net2_poll (&item, 1, 0) == -EAGAIN && !item.revents && !leases);
  current_busy = 100; began = now;
  assert (__xos_net2_poll (&item, 1, 20) == 0 && !item.revents && now == began + 20000000 && !leases);
  current_busy = 0;
  began = now;
  assert (__xos_net2_poll (&item, 1, 0) == 1 && item.revents == POLLOUT && now == began);
  item.events = POLLIN; freeze_page = 1; now += 100;
  assert (__xos_net2_poll (&item, 1, 0) == -EAGAIN && !item.revents && !leases);
  freeze_page = 0;
  assert (__xos_net2_poll (&item, 1, 0) == -EAGAIN && !item.revents);
  advance_page_on_peer = 1;
  assert (__xos_net2_poll (&item, 1, 0) == 0 && !item.revents);
  shared_page.sequence |= 1; freeze_page = 1;
  assert (__xos_net2_poll (&item, 1, 0) == -EAGAIN && !item.revents);
  freeze_page = 0; shared_page.sequence = 2;
  /* The mixed-wait adapter probes an already retained description, with no
     RPC, waiting or forged negative freshness at the captured wait entry. */
  advance_page_on_peer = 0; publish_page ();
  struct xos_file_lease retained_lease;
  assert (!__xos_file_poll_lease_acquire (3, &retained_lease));
  short retained_events = 0;
  const xos_u64 entered = now;
  const unsigned int retained_queries = calls[xos_net2_readiness];
  assert (!__xos_net2_poll_description (&retained_lease, POLLOUT, &retained_events, entered)
          && retained_events == POLLOUT && now == entered);
  assert (__xos_net2_poll_description (&retained_lease, POLLIN, &retained_events, entered) == -EAGAIN
          && !retained_events && now == entered);
  ++now; publish_page ();
  assert (!__xos_net2_poll_description (&retained_lease, POLLIN, &retained_events, entered)
          && !retained_events && calls[xos_net2_readiness] == retained_queries);
  __xos_file_poll_lease_release (&retained_lease);
  assert (__xos_net2_shutdown_fd (3, SHUT_RD) == 0);
  assert (__xos_net2_stream_fd (3, &malformed, 1, 0) == 0);
  assert (__xos_net2_poll (&item, 1, 0) == 1 && item.revents == (POLLIN | POLLHUP));
  assert (__xos_net2_shutdown_fd (3, SHUT_RDWR) == 0);
  assert (__xos_net2_stream_fd (3, &malformed, 1, 1) == -EPIPE);
  for (int mode = 1; mode <= 2; ++mode)
    {
      reset_fixture ();
      assert (__xos_net2_connect_fd (5, 0x0a000202, 9) == 0);
      pending_connect = 1; connect_interleave = mode; began = now;
      assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0 && !leases);
      assert (now == began + 1000000 && status_handle == 18 && sent_handle == 17
              && calls[xos_net2_open] == 2 && calls[xos_net2_status] == 1 && !closes);
      assert (__xos_net2_stream_fd (4, (void *) "x", 1, 1) == 1 && sent_handle == 18);
      if (mode == 2)
        assert (__xos_net2_stream_fd (3, (void *) "x", 1, 1) == 1 && sent_handle == 17);
    }
  reset_fixture ();
  assert (__xos_net2_connect_fd (5, 0x0a000202, 9) == 0);
  pending_connect = 1; connect_interleave = 3;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == -ENETDOWN && !leases);
  assert (!calls[xos_net2_status] && !calls[xos_net2_cancel] && name_connections == 2);
  assert (__xos_net2_stream_fd (5, (void *) "x", 1, 1) == 1 && sent_handle == 19);
  __xos_net2_retire (route_for_fd[3]); __xos_net2_reap ();
  assert (!calls[xos_net2_cancel] && closes == 2);
  assert (__xos_net2_stream_fd (5, (void *) "x", 1, 1) == 1 && sent_handle == 19);
  reset_fixture (); pending_connect = 1; connect_interleave = 4; began = now;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == -ETIMEDOUT && !leases);
  assert (now == began + 30001000000ULL && calls[xos_net2_open] == 1
          && !calls[xos_net2_status] && !calls[xos_net2_cancel]);

  reset_fixture (); page_mode = nonblocking = pending_connect = 1;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == -EINPROGRESS);
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == -EALREADY);
  pending_connect = 0; item.events = POLLOUT;
  assert (__xos_net2_poll (&item, 1, 0) == 1 && item.revents == POLLOUT);
  int socket_error = -1;
  assert (__xos_net2_error_fd (3, &socket_error) == 0 && socket_error == 0);
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == -EISCONN);
  reset_fixture (); page_mode = 1;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0);
  release_error = -107;
  __xos_net2_retire (route_for_fd[3]); __xos_net2_reap ();
  assert (release_attempts == 1);
  route_for_fd[3] = __xos_net2_alloc ();
  unsigned int before_connections = name_connections;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == -EAGAIN && name_connections == before_connections);
  release_error = 0;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0 && release_attempts == 3);
  __xos_net2_retire (route_for_fd[3]); __xos_net2_reap ();
  reset_fixture (); page_mode = drop_bind_reply = 1;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) < 0 && !consent_id && release_attempts == 1);
  reset_fixture (); page_mode = wrong_binding = 1;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == -EPROTO && !consent_id && release_attempts == 1);
  reset_fixture (); page_mode = consent_busy = 1; consent_id = 999;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == -EAGAIN && consent_id == 999 &&
          !calls[xos_net2_readiness_bind] && !release_attempts);
  consent_id = 0;
  reset_fixture (); page_mode = 1;
  /* Boundary model of a full eight-handle budget, followed by one local release. */
  held_handle_credits = 8;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == -ENOBUFS && !consent_id &&
          !consent_receipt && !server_bound && !closes && name_connections == 1 &&
          authorize_attempts == 1 && finish_attempts == 1 && !release_attempts && held_handle_credits == 8);
  const xos_u64 quota_sequence = request.sequence;
  struct xos_net2_grant_close held = { .version = 1, .size = sizeof (held), .handle = 990 };
  assert (!__xos_file_test_trap (88, 24, (xos_u64) &held, 0) && held_handle_credits == 7);
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0 && !consent_id && server_bound &&
          !closes && name_connections == 1 && authorize_attempts == 2 && finish_attempts == 2 &&
          !release_attempts && calls[xos_net2_capabilities] == 1 && calls[xos_net2_readiness_bind] == 2 &&
          calls[xos_net2_open] == 1 && request.sequence == quota_sequence + 2);
  reset_fixture (); page_mode = 1; finish_failures = 1;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == -ENOBUFS && consent_id &&
          consent_receipt == 991 && !server_bound && closes);
  const xos_u64 retained = consent_id;
  const unsigned int previous_authorizations = authorize_attempts, previous_connections = name_connections;
  finish_failures = 1;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == -ENOBUFS && consent_id == retained &&
          authorize_attempts == previous_authorizations && name_connections == previous_connections);
  release_error = -107;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == -EAGAIN && !consent_id &&
          name_connections == previous_connections && release_attempts == 1);
  release_error = 0;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0 && !consent_id &&
          name_connections == previous_connections + 1 && release_attempts == 2 && calls[xos_net2_readiness_bind] == 2);
  reset_fixture (); page_mode = 1; finish_failures = 1;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == -ENOBUFS && consent_id);
  consent_id = 999; consent_busy = 1; /* Our old id is stale; another caller now owns the slot. */
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == -EAGAIN && consent_id == 999 && !release_attempts);
  consent_busy = 0; consent_id = 0;
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9) == 0 && !consent_id);
  reset_fixture (); nonblocking = 1;
  __xos_net2_retire (route_for_fd[3]); __xos_net2_reap ();
  route_for_fd[3] = route_for_fd[4] = __xos_net2_alloc_type (SOCK_DGRAM);
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9000) == 0 && open_transport == xos_net2_udp);
  assert (__xos_net2_stream_fd (3, NULL, 0, 1) == 0 && calls[xos_net2_send] == 1);
  unsigned char datagram[1025]; memset (datagram, 1, sizeof (datagram));
  assert (__xos_net2_stream_fd (3, datagram, sizeof (datagram), 1) == -EMSGSIZE && calls[xos_net2_send] == 1);
  assert (__xos_net2_stream_fd (4, datagram, 1024, 1) == 1024 && calls[xos_net2_send] == 2);
  datagram_bytes = 1024;
  assert (__xos_net2_stream_fd (3, datagram, 7, 0) == 7 && datagram_bytes == -1);
  for (unsigned int i = 0; i < 7; ++i) assert (datagram[i] == (unsigned char) (i * 37 + 11));
  assert (__xos_net2_stream_fd (3, datagram, 7, 0) == -EAGAIN);
  datagram_bytes = 0;
  assert (__xos_net2_stream_fd (3, datagram, sizeof (datagram), 0) == 0 && datagram_bytes == -1);
  datagram_bytes = 17;
  assert (__xos_net2_stream_fd (3, NULL, 0, 0) == 0 && datagram_bytes == -1);
  __xos_net2_retire (route_for_fd[3]); __xos_net2_reap ();
  assert (calls[xos_net2_close] == 1 && !leases);
  reset_fixture ();
  const unsigned char ipv6_peer[16] = { 0xfd, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2 };
  assert (__xos_net2_connect_ipv6_fd (3, ipv6_peer, 9000) == -EAFNOSUPPORT);
  __xos_net2_retire (route_for_fd[3]); __xos_net2_reap ();
  route_for_fd[3] = __xos_net2_alloc_family (AF_INET6, SOCK_DGRAM);
  assert (__xos_net2_connect_fd (3, 0x0a000202, 9000) == -EAFNOSUPPORT);
  old_server = 1;
  assert (__xos_net2_connect_ipv6_fd (3, ipv6_peer, 9000) == -EOPNOTSUPP && !calls[xos_net2_open_endpoint]);
  old_server = 0;
  assert (__xos_net2_connect_ipv6_fd (3, ipv6_peer, 9000) == 0 && calls[xos_net2_open_endpoint] == 1);
  struct xos_net2_endpoint endpoint; memcpy (&endpoint, request.data, sizeof (endpoint));
  assert (request.action == xos_net2_open_endpoint && request.length == sizeof (endpoint) &&
          endpoint.revision == 1 && endpoint.family == 6 && endpoint.port == 9000 &&
          !memcmp (endpoint.address, ipv6_peer, sizeof (ipv6_peer)) && !request.address && !request.port);
  assert (__xos_net2_stream_fd (3, datagram, 1024, 1) == 1024 && open_transport == xos_net2_udp && !leases);
  puts ("PASS actual glibc Net2 bridge: bounded mixed polling, delayed pipe/close, timeout, concurrent connect progress, FD lease and session isolation, same-session quota retry, owned receipt retry, fresh-session bind, deferred release, stale-id isolation");
  return 0;
}
