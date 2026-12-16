#ifndef MORPH_FCGI_STREAM_TRANSPORT_H
#define MORPH_FCGI_STREAM_TRANSPORT_H

#include <fastcgi.h>
#include <nb/buf.h>
#include <stdbool.h>
#include <uv.h>

enum stream_event { STREAM_DUE, STREAM_SENT, STREAM_DISCONNECTED, STREAM_RELEASED };

/* All transport operations and callbacks belong to the loop thread.
 * A successful open takes the descriptor. Close even after a failed open.
 * STREAM_RELEASED is the last callback, possibly synchronous on open failure. */
struct stream_transport {
	union {
		uv_pipe_t pipe;
		uv_tcp_t tcp;
	} socket;
	uv_stream_t *stream;
	uv_timer_t timer;
	uv_write_t write;
	void *context;
	void (*event)(void *, enum stream_event);
	unsigned handles;
	int request_id;
	bool closing;
	bool ending;
	FCGI_Header header;
	FCGI_EndRequestRecord end;
	nb_buf *output;
	char input[256];
};

int stream_transport_open(struct stream_transport *io, uv_loop_t *loop, int fd, int request_id,
			  void *context, void (*event)(void *, enum stream_event));
int stream_transport_watch(struct stream_transport *io);
void stream_transport_close(struct stream_transport *io);
void stream_transport_wait(struct stream_transport *io, uint64_t delay);
void stream_transport_send(struct stream_transport *io, nb_buf *output, bool ending);

#endif
