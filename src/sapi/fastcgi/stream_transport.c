/* libfcgi accepts the request. From handoff through END_REQUEST, only the
 * loop owns the socket. Never mix libfcgi buffered writes with uv_write. */
#include "stream_transport.h"
#include <nb/err.h>

#define STREAM_WRITE_TIMEOUT_MS 5000

static void transport_closed(uv_handle_t *handle)
{
	struct stream_transport *io = handle->data;
	if (!--io->handles)
		io->event(io->context, STREAM_RELEASED);
}

void stream_transport_close(struct stream_transport *io)
{
	io->closing = true;
	if (!io->handles) {
		io->event(io->context, STREAM_RELEASED);
		return;
	}

	if (io->stream)
		uv_close((uv_handle_t *)io->stream, transport_closed);

	uv_close((uv_handle_t *)&io->timer, transport_closed);
}

static void transport_alloc(uv_handle_t *handle, size_t suggested, uv_buf_t *buf)
{
	struct stream_transport *io = handle->data;
	*buf = uv_buf_init(io->input, sizeof(io->input));
}

static void transport_read(uv_stream_t *stream, ssize_t count, const uv_buf_t *buf)
{
	struct stream_transport *io = stream->data;
	if (count < 0) {
		uv_read_stop(stream);
		io->event(io->context, STREAM_DISCONNECTED);
	}
}

static void transport_timer(uv_timer_t *timer)
{
	struct stream_transport *io = timer->data;
	io->event(io->context, io->output ? STREAM_DISCONNECTED : STREAM_DUE);
}

void stream_transport_wait(struct stream_transport *io, uint64_t delay)
{
	if (uv_timer_start(&io->timer, transport_timer, delay, 0))
		io->event(io->context, STREAM_DISCONNECTED);
}

int stream_transport_open(struct stream_transport *io, uv_loop_t *loop, int fd, int request_id,
			  void *context, void (*event)(void *, enum stream_event))
{
	io->context = context;
	io->event = event;
	io->request_id = request_id;
	if (uv_timer_init(loop, &io->timer))
		return NB_ERR_IO;

	io->handles++;
	io->timer.data = io;
	bool tcp = uv_guess_handle(fd) == UV_TCP;
	if (tcp) {
		if (uv_tcp_init(loop, &io->socket.tcp))
			return NB_ERR_IO;

		io->stream = (uv_stream_t *)&io->socket.tcp;
	} else {
		if (uv_pipe_init(loop, &io->socket.pipe, 0))
			return NB_ERR_IO;

		io->stream = (uv_stream_t *)&io->socket.pipe;
	}

	io->handles++;
	io->stream->data = io;
	int rc = tcp ? uv_tcp_open(&io->socket.tcp, fd) : uv_pipe_open(&io->socket.pipe, fd);
	if (rc)
		return NB_ERR_IO;

	return NB_OK;
}

static FCGI_Header record_header(int request_id, unsigned char type, size_t length)
{
	return (FCGI_Header){.version = FCGI_VERSION_1,
			     .type = type,
			     .requestIdB1 = (unsigned char)(request_id >> 8),
			     .requestIdB0 = (unsigned char)request_id,
			     .contentLengthB1 = (unsigned char)(length >> 8),
			     .contentLengthB0 = (unsigned char)length};
}

static void transport_write(uv_write_t *write, int status);

/* At most one record is in flight. Header and payload stay borrowed until
 * completion, including cancellation. uv_write handles partial socket writes. */
void stream_transport_send(struct stream_transport *io, nb_buf *output, bool ending)
{
	size_t bytes = nb_buf_len(output);
	if (bytes > FCGI_MAX_LENGTH)
		bytes = FCGI_MAX_LENGTH;

	io->output = output;
	io->ending = ending;
	io->header = record_header(io->request_id, FCGI_STDOUT, bytes);
	uv_buf_t buffers[2];
	buffers[0] = uv_buf_init((char *)&io->header, sizeof(io->header));
	if (ending) {
		io->end.header =
			record_header(io->request_id, FCGI_END_REQUEST, sizeof(io->end.body));
		io->end.body.protocolStatus = FCGI_REQUEST_COMPLETE;
		buffers[1] = uv_buf_init((char *)&io->end, sizeof(io->end));
	} else {
		buffers[1] = uv_buf_init((char *)nb_buf_cstr(output), (unsigned int)bytes);
	}

	io->write.data = io;
	if (uv_write(&io->write, io->stream, buffers, 2, transport_write)) {
		io->event(io->context, STREAM_DISCONNECTED);
		return;
	}

	stream_transport_wait(io, STREAM_WRITE_TIMEOUT_MS);
}

static void transport_write(uv_write_t *write, int status)
{
	struct stream_transport *io = write->data;
	if (io->closing)
		return;

	uv_timer_stop(&io->timer);
	if (status || io->ending) {
		io->event(io->context, STREAM_DISCONNECTED);
		return;
	}

	nb_buf_consume(io->output, FCGI_MAX_LENGTH);
	if (!nb_buf_empty(io->output)) {
		stream_transport_send(io, io->output, false);
		return;
	}

	io->output = NULL;
	io->event(io->context, STREAM_SENT);
}

int stream_transport_watch(struct stream_transport *io)
{
	int rc = uv_read_start(io->stream, transport_alloc, transport_read);
	return rc ? NB_ERR_IO : NB_OK;
}
