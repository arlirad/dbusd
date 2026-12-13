#pragma once

#include <stddef.h>
#include <stdint.h>

/* D-Bus message codec: fixed header, header fields and the body helpers the
 * broker needs.  Everything is bounds checked; a malformed message is an
 * error, never a read past the buffer. */

#define DBUS_HEADER_SIZE 16u
#define DBUS_MAX_MESSAGE (128u * 1024u * 1024u)
#define DBUS_MAX_ARRAY_DEPTH 32u
#define DBUS_MAX_SIGNATURE 255u

enum dbus_message_type {
    DBUS_METHOD_CALL   = 1,
    DBUS_METHOD_RETURN = 2,
    DBUS_ERROR         = 3,
    DBUS_SIGNAL        = 4,
};

enum dbus_message_flag {
    DBUS_NO_REPLY_EXPECTED = 0x1,
    DBUS_NO_AUTO_START     = 0x2,
    DBUS_ALLOW_INTERACTIVE = 0x4,
};

enum dbus_field_code {
    DBUS_FIELD_PATH         = 1,
    DBUS_FIELD_INTERFACE    = 2,
    DBUS_FIELD_MEMBER       = 3,
    DBUS_FIELD_ERROR_NAME   = 4,
    DBUS_FIELD_REPLY_SERIAL = 5,
    DBUS_FIELD_DESTINATION  = 6,
    DBUS_FIELD_SENDER       = 7,
    DBUS_FIELD_SIGNATURE    = 8,
    DBUS_FIELD_UNIX_FDS     = 9,
};

/* A parsed header.  The string pointers borrow from the message buffer, which
 * keeps them NUL terminated as the wire format requires. */
struct dbus_header {
    uint8_t  endianness; /* 'l' or 'B' */
    uint8_t  type;
    uint8_t  flags;
    uint8_t  version;
    uint32_t body_length;
    uint32_t serial;
    uint32_t fields_length;
    size_t   body_offset;

    const char* path;
    const char* interface;
    const char* member;
    const char* error_name;
    const char* destination;
    const char* sender;
    const char* signature;

    uint32_t reply_serial;
    uint32_t unix_fds;

    int has_reply_serial;
    int has_unix_fds;
};

/* True when `signature` is a complete, well-formed D-Bus signature. */
int dbus_signature_valid(const char* signature);

/* Total message size (header + fields padding + body), or 0 when `size` does
 * not hold the fixed header or the declared sizes overflow. */
size_t dbus_message_size(const uint8_t* data, size_t size);

/* Parse the fixed header and every header field.  Returns 0 on success. */
int dbus_header_parse(const uint8_t* data, size_t size, struct dbus_header* out);

struct dbus_fields {
    const char* path;
    const char* interface;
    const char* member;
    const char* error_name;
    const char* destination;
    const char* sender;
    const char* signature;
    uint32_t    reply_serial;
    uint32_t    unix_fds;
};

/* Encode one message.  Fields are written in the canonical libdbus order
 * (path, destination, interface, member, error, reply serial, sender,
 * signature, unix fds) in little endian.  Returns 0 and stores the byte count. */
int dbus_message_build(uint8_t* out, size_t capacity, size_t* written, uint8_t type,
                       uint8_t flags, uint32_t serial, const struct dbus_fields* fields,
                       const void* body, uint32_t body_length);

/* Reader over one message (absolute offsets, so alignment is relative to the
 * message start).  `offset` is usually DBUS_HEADER_SIZE or body_offset. */
struct dbus_reader {
    const uint8_t* data;
    size_t         size;
    size_t         offset;
    int            big_endian;
    int            failed;
};

void dbus_reader_init(struct dbus_reader* reader, const uint8_t* data, size_t size,
                      size_t offset, int big_endian);

int dbus_reader_u32(struct dbus_reader* reader, uint32_t* value);
/* The string is NUL terminated in the buffer; no copy is made. */
int dbus_reader_string(struct dbus_reader* reader, const char** value);

/* Writer over one message buffer, same alignment rules. */
struct dbus_writer {
    uint8_t* data;
    size_t   capacity;
    size_t   offset;
    int      big_endian;
    int      failed;
};

void dbus_writer_init(struct dbus_writer* writer, uint8_t* data, size_t capacity,
                      size_t offset, int big_endian);

int dbus_writer_u8(struct dbus_writer* writer, uint8_t value);
int dbus_writer_u32(struct dbus_writer* writer, uint32_t value);
int dbus_writer_bytes(struct dbus_writer* writer, const void* data, size_t size);
int dbus_writer_string(struct dbus_writer* writer, const char* value);
int dbus_writer_signature(struct dbus_writer* writer, const char* value);
