#ifndef MORPH_FCGI_ADAPTERS_TURN_EVENTS_H
#define MORPH_FCGI_ADAPTERS_TURN_EVENTS_H
struct runtime_message;
struct fcgi_turn_job;
int fcgi_turn_events_message(struct fcgi_turn_job *view, const struct runtime_message *message);
#endif
