// sd-bus, looked for when the program runs: in libsystemd, or in elogind's where there is no systemd. Without them
// there is no bus: no media keys, notifications nor tray icon, and the rest works.
// shortcut: basu will not do, its tables have another shape. Worth one of its own if somebody has only that.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <systemd/sd-bus.h>

#define BUS_CALLS(X) \
    X(sd_bus_add_match) X(sd_bus_add_object_vtable) X(sd_bus_call_async) X(sd_bus_call_method) \
    X(sd_bus_call_method_async) X(sd_bus_emit_properties_changed_strv) X(sd_bus_emit_signal) X(sd_bus_error_set) \
    X(sd_bus_error_set_errno) X(sd_bus_flush) X(sd_bus_flush_close_unref) X(sd_bus_get_fd) \
    X(sd_bus_get_property_trivial) X(sd_bus_get_unique_name) X(sd_bus_message_append) X(sd_bus_message_append_array) \
    X(sd_bus_message_close_container) X(sd_bus_message_get_member) X(sd_bus_message_is_method_error) \
    X(sd_bus_message_new_method_call) X(sd_bus_message_new_method_return) X(sd_bus_message_open_container) \
    X(sd_bus_message_read) X(sd_bus_message_read_array) X(sd_bus_message_set_auto_start) \
    X(sd_bus_message_set_expect_reply) X(sd_bus_message_unref) X(sd_bus_new) X(sd_bus_open_user) X(sd_bus_process) \
    X(sd_bus_reply_method_return) X(sd_bus_request_name) X(sd_bus_send) X(sd_bus_set_address) \
    X(sd_bus_set_bus_client) X(sd_bus_set_method_call_timeout) X(sd_bus_start) X(sd_bus_unref)

#define X(f) __typeof__(f) *f;
typedef struct { BUS_CALLS(X) } bus_calls;
#undef X
extern bus_calls bd_bus; // in media.c; bd_connect fills it

#define sd_bus_add_match bd_bus.sd_bus_add_match
#define sd_bus_add_object_vtable bd_bus.sd_bus_add_object_vtable
#define sd_bus_call_async bd_bus.sd_bus_call_async
#define sd_bus_call_method bd_bus.sd_bus_call_method
#define sd_bus_call_method_async bd_bus.sd_bus_call_method_async
#define sd_bus_emit_properties_changed_strv bd_bus.sd_bus_emit_properties_changed_strv
#define sd_bus_emit_signal bd_bus.sd_bus_emit_signal
#define sd_bus_error_set bd_bus.sd_bus_error_set
#define sd_bus_error_set_errno bd_bus.sd_bus_error_set_errno
#define sd_bus_flush bd_bus.sd_bus_flush
#define sd_bus_flush_close_unref bd_bus.sd_bus_flush_close_unref
#define sd_bus_get_fd bd_bus.sd_bus_get_fd
#define sd_bus_get_property_trivial bd_bus.sd_bus_get_property_trivial
#define sd_bus_get_unique_name bd_bus.sd_bus_get_unique_name
#define sd_bus_message_append bd_bus.sd_bus_message_append
#define sd_bus_message_append_array bd_bus.sd_bus_message_append_array
#define sd_bus_message_close_container bd_bus.sd_bus_message_close_container
#define sd_bus_message_get_member bd_bus.sd_bus_message_get_member
#define sd_bus_message_is_method_error bd_bus.sd_bus_message_is_method_error
#define sd_bus_message_new_method_call bd_bus.sd_bus_message_new_method_call
#define sd_bus_message_new_method_return bd_bus.sd_bus_message_new_method_return
#define sd_bus_message_open_container bd_bus.sd_bus_message_open_container
#define sd_bus_message_read bd_bus.sd_bus_message_read
#define sd_bus_message_read_array bd_bus.sd_bus_message_read_array
#define sd_bus_message_set_auto_start bd_bus.sd_bus_message_set_auto_start
#define sd_bus_message_set_expect_reply bd_bus.sd_bus_message_set_expect_reply
#define sd_bus_message_unref bd_bus.sd_bus_message_unref
#define sd_bus_new bd_bus.sd_bus_new
#define sd_bus_open_user bd_bus.sd_bus_open_user
#define sd_bus_process bd_bus.sd_bus_process
#define sd_bus_reply_method_return bd_bus.sd_bus_reply_method_return
#define sd_bus_request_name bd_bus.sd_bus_request_name
#define sd_bus_send bd_bus.sd_bus_send
#define sd_bus_set_address bd_bus.sd_bus_set_address
#define sd_bus_set_bus_client bd_bus.sd_bus_set_bus_client
#define sd_bus_set_method_call_timeout bd_bus.sd_bus_set_method_call_timeout
#define sd_bus_start bd_bus.sd_bus_start
#define sd_bus_unref bd_bus.sd_bus_unref

// address "" is the session bus. NULL if there is none.
sd_bus *bd_connect(const uint8_t *address, size_t n);
