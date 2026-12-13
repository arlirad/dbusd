#include "message.h"

#include <string.h>

static int is_basic(char type) {
    switch (type) {
    case 'y':
    case 'b':
    case 'n':
    case 'q':
    case 'i':
    case 'u':
    case 'x':
    case 't':
    case 'd':
    case 's':
    case 'o':
    case 'g':
    case 'h':
        return 1;
    default:
        return 0;
    }
}

static size_t alignment_for(char type) {
    switch (type) {
    case 'y':
    case 'g':
    case 'v':
        return 1;
    case 'n':
    case 'q':
        return 2;
    case 'b':
    case 'i':
    case 'u':
    case 's':
    case 'o':
    case 'a':
    case 'h':
        return 4;
    case 'x':
    case 't':
    case 'd':
    case '(':
    case '{':
        return 8;
    default:
        return 0;
    }
}

static size_t basic_size(char type) {
    switch (type) {
    case 'y':
        return 1;
    case 'n':
    case 'q':
        return 2;
    case 'b':
    case 'i':
    case 'u':
    case 'h':
        return 4;
    case 'x':
    case 't':
    case 'd':
        return 8;
    default:
        return 0;
    }
}

/* ---- signatures ------------------------------------------------------ */

static int signature_one(const char* text, size_t length, size_t* at, int depth,
                         int in_array) {
    if (depth > 32 || *at >= length)
        return -1;

    const char type = text[(*at)++];

    if (is_basic(type))
        return 0;

    if (type == 'v')
        return 0;

    if (type == 'a') {
        if (*at >= length)
            return -1;

        return signature_one(text, length, at, depth + 1, 1);
    }

    if (type == '(') {
        size_t members = 0;

        while (*at < length && text[*at] != ')') {
            if (signature_one(text, length, at, depth + 1, 0) != 0)
                return -1;

            ++members;
        }

        if (*at >= length || text[(*at)++] != ')' || members == 0)
            return -1;

        return 0;
    }

    if (type == '{') {
        if (!in_array || *at >= length || !is_basic(text[*at]))
            return -1;

        ++*at;

        if (signature_one(text, length, at, depth + 1, 0) != 0)
            return -1;

        if (*at >= length || text[(*at)++] != '}')
            return -1;

        return 0;
    }

    return -1;
}

int dbus_signature_valid(const char* signature) {
    if (signature == NULL)
        return 0;

    const size_t length = strlen(signature);
    if (length > DBUS_MAX_SIGNATURE)
        return 0;

    size_t at = 0;

    while (at < length) {
        if (signature_one(signature, length, &at, 0, 0) != 0)
            return 0;
    }

    return 1;
}

/* ---- reader ---------------------------------------------------------- */

static int reader_need(struct dbus_reader* reader, size_t count) {
    if (reader->failed || count > reader->size - reader->offset) {
        reader->failed = 1;

        return -1;
    }

    return 0;
}

static int reader_align(struct dbus_reader* reader, size_t boundary) {
    const size_t remainder = reader->offset % boundary;
    if (remainder == 0)
        return 0;

    if (reader_need(reader, boundary - remainder) != 0)
        return -1;

    reader->offset += boundary - remainder;

    return 0;
}

static uint32_t load_u32(const uint8_t* data, int big_endian) {
    if (big_endian)
        return (uint32_t) data[0] << 24 | (uint32_t) data[1] << 16 |
               (uint32_t) data[2] << 8 | data[3];

    return (uint32_t) data[3] << 24 | (uint32_t) data[2] << 16 | (uint32_t) data[1] << 8 |
           data[0];
}

void dbus_reader_init(struct dbus_reader* reader, const uint8_t* data, size_t size,
                      size_t offset, int big_endian) {
    reader->data       = data;
    reader->size       = size;
    reader->offset     = offset;
    reader->big_endian = big_endian;
    reader->failed     = offset > size;
}

int dbus_reader_u32(struct dbus_reader* reader, uint32_t* value) {
    if (reader == NULL || value == NULL || reader_align(reader, 4) != 0 ||
        reader_need(reader, 4) != 0)
        return -1;

    *value = load_u32(reader->data + reader->offset, reader->big_endian);
    reader->offset += 4;

    return 0;
}

int dbus_reader_string(struct dbus_reader* reader, const char** value) {
    if (reader == NULL || value == NULL || reader_align(reader, 4) != 0)
        return -1;

    uint32_t length = 0;

    if (dbus_reader_u32(reader, &length) != 0 ||
        reader_need(reader, (size_t) length + 1) != 0)
        return -1;

    const uint8_t* text = reader->data + reader->offset;

    if (text[length] != '\0')
        return -1;

    *value = (const char*) text;
    reader->offset += (size_t) length + 1;

    return 0;
}

static int reader_signature(struct dbus_reader* reader, const char** value) {
    if (reader == NULL || value == NULL || reader_need(reader, 1) != 0)
        return -1;

    const uint8_t length = reader->data[reader->offset++];

    if (reader_need(reader, (size_t) length + 1) != 0)
        return -1;

    const uint8_t* text = reader->data + reader->offset;

    if (text[length] != '\0')
        return -1;

    *value = (const char*) text;
    reader->offset += (size_t) length + 1;

    return 0;
}

static int skip_one(struct dbus_reader* reader, const char* signature, size_t* at,
                    int depth);

static int skip_sequence(struct dbus_reader* reader, const char* signature, size_t* at,
                         int depth, char terminator) {
    while (signature[*at] != '\0' && signature[*at] != terminator) {
        if (skip_one(reader, signature, at, depth) != 0)
            return -1;
    }

    return 0;
}

static int skip_one(struct dbus_reader* reader, const char* signature, size_t* at,
                    int depth) {
    if (depth > 64 || signature[*at] == '\0')
        return -1;

    const char type = signature[(*at)++];

    const size_t basic = basic_size(type);

    if (basic != 0)
        return reader_align(reader, alignment_for(type)) == 0 &&
                       reader_need(reader, basic) == 0
                   ? (reader->offset += basic, 0)
                   : -1;

    if (type == 's' || type == 'o') {
        const char* value = NULL;

        return dbus_reader_string(reader, &value);
    }

    if (type == 'g') {
        const char* value = NULL;

        return reader_signature(reader, &value);
    }

    if (type == 'v') {
        const char* contained = NULL;

        if (reader_signature(reader, &contained) != 0 || !dbus_signature_valid(contained))
            return -1;

        size_t inner = 0;

        return skip_one(reader, contained, &inner, depth + 1);
    }

    if (type == 'a') {
        if (reader_align(reader, 4) != 0)
            return -1;

        uint32_t length = 0;

        if (dbus_reader_u32(reader, &length) != 0)
            return -1;

        const size_t element_start = *at;

        if (reader_align(reader, alignment_for(signature[*at])) != 0 ||
            length > reader->size - reader->offset)
            return -1;

        const size_t end = reader->offset + length;

        while (reader->offset < end) {
            size_t element = element_start;

            if (skip_one(reader, signature, &element, depth + 1) != 0)
                return -1;
        }

        return reader->offset == end ? 0 : -1;
    }

    if (type == '(') {
        if (reader_align(reader, 8) != 0 ||
            skip_sequence(reader, signature, at, depth + 1, ')') != 0)
            return -1;

        if (signature[*at] != ')')
            return -1;

        ++*at;

        return 0;
    }

    if (type == '{') {
        if (reader_align(reader, 8) != 0 ||
            skip_sequence(reader, signature, at, depth + 1, '}') != 0)
            return -1;

        if (signature[*at] != '}')
            return -1;

        ++*at;

        return 0;
    }

    return -1;
}

/* ---- header ---------------------------------------------------------- */

size_t dbus_message_size(const uint8_t* data, size_t size) {
    if (data == NULL || size < DBUS_HEADER_SIZE)
        return 0;

    if (data[0] != 'l' && data[0] != 'B')
        return 0;

    const int big_endian = data[0] == 'B';

    const uint32_t body_length   = load_u32(data + 4, big_endian);
    const uint32_t fields_length = load_u32(data + 12, big_endian);

    const size_t fields_end = (size_t) DBUS_HEADER_SIZE + fields_length;

    if (fields_end < DBUS_HEADER_SIZE || fields_end > size)
        return 0;

    const size_t body_offset = (fields_end + 7u) & ~(size_t) 7u;

    if (body_offset > size || body_length > size - body_offset)
        return 0;

    return body_offset + body_length;
}

int dbus_header_parse(const uint8_t* data, size_t size, struct dbus_header* out) {
    if (data == NULL || out == NULL || size < DBUS_HEADER_SIZE)
        return -1;

    if (data[0] != 'l' && data[0] != 'B')
        return -1;

    memset(out, 0, sizeof *out);

    const int big_endian = data[0] == 'B';

    out->endianness    = data[0];
    out->type          = data[1];
    out->flags         = data[2];
    out->version       = data[3];
    out->body_length   = load_u32(data + 4, big_endian);
    out->serial        = load_u32(data + 8, big_endian);
    out->fields_length = load_u32(data + 12, big_endian);

    if (out->version != 1 || out->type < DBUS_METHOD_CALL || out->type > DBUS_SIGNAL ||
        out->serial == 0)
        return -1;

    const size_t fields_end = (size_t) DBUS_HEADER_SIZE + out->fields_length;

    if (fields_end < DBUS_HEADER_SIZE || fields_end > size)
        return -1;

    const size_t body_offset = (fields_end + 7u) & ~(size_t) 7u;

    if (body_offset > size || out->body_length > size - body_offset)
        return -1;

    out->body_offset = body_offset;

    struct dbus_reader reader;

    dbus_reader_init(&reader, data, size, DBUS_HEADER_SIZE, big_endian);

    while (reader.offset < fields_end) {
        if (reader_align(&reader, 8) != 0 || reader.offset >= fields_end)
            break;

        if (reader_need(&reader, 1) != 0)
            return -1;

        const uint8_t code = reader.data[reader.offset++];

        const char* variant_signature = NULL;

        if (reader_signature(&reader, &variant_signature) != 0 ||
            !dbus_signature_valid(variant_signature) || variant_signature[1] != '\0')
            return -1;

        const char type = variant_signature[0];

        if (code == DBUS_FIELD_PATH || code == DBUS_FIELD_INTERFACE ||
            code == DBUS_FIELD_MEMBER || code == DBUS_FIELD_ERROR_NAME ||
            code == DBUS_FIELD_DESTINATION || code == DBUS_FIELD_SENDER) {
            const char* value = NULL;

            if ((type != 's' && type != 'o') || dbus_reader_string(&reader, &value) != 0)
                return -1;

            const char** slot = code == DBUS_FIELD_PATH        ? &out->path
                                : code == DBUS_FIELD_INTERFACE ? &out->interface
                                : code == DBUS_FIELD_MEMBER    ? &out->member
                                : code == DBUS_FIELD_ERROR_NAME ? &out->error_name
                                : code == DBUS_FIELD_DESTINATION ? &out->destination
                                                                : &out->sender;

            if (*slot != NULL)
                return -1;

            *slot = value;
        }
        else if (code == DBUS_FIELD_REPLY_SERIAL) {
            if (type != 'u' || out->has_reply_serial ||
                dbus_reader_u32(&reader, &out->reply_serial) != 0)
                return -1;

            out->has_reply_serial = 1;
        }
        else if (code == DBUS_FIELD_SIGNATURE) {
            const char* value = NULL;

            if (type != 'g' || out->signature != NULL ||
                reader_signature(&reader, &value) != 0 || !dbus_signature_valid(value))
                return -1;

            out->signature = value;
        }
        else if (code == DBUS_FIELD_UNIX_FDS) {
            if (type != 'u' || out->has_unix_fds ||
                dbus_reader_u32(&reader, &out->unix_fds) != 0)
                return -1;

            out->has_unix_fds = 1;
        }
        else {
            size_t at = 0;

            if (skip_one(&reader, variant_signature, &at, 1) != 0)
                return -1;
        }
    }

    return reader.failed || reader.offset != fields_end ? -1 : 0;
}

/* ---- writer ---------------------------------------------------------- */

void dbus_writer_init(struct dbus_writer* writer, uint8_t* data, size_t capacity,
                      size_t offset, int big_endian) {
    writer->data       = data;
    writer->capacity   = capacity;
    writer->offset     = offset;
    writer->big_endian = big_endian;
    writer->failed     = offset > capacity;
}

static int writer_need(struct dbus_writer* writer, size_t count) {
    if (writer->failed || count > writer->capacity - writer->offset) {
        writer->failed = 1;

        return -1;
    }

    return 0;
}

static int writer_align(struct dbus_writer* writer, size_t boundary) {
    const size_t remainder = writer->offset % boundary;
    if (remainder == 0)
        return 0;

    const size_t padding = boundary - remainder;

    if (writer_need(writer, padding) != 0)
        return -1;

    memset(writer->data + writer->offset, 0, padding);

    writer->offset += padding;

    return 0;
}

int dbus_writer_u8(struct dbus_writer* writer, uint8_t value) {
    if (writer_need(writer, 1) != 0)
        return -1;

    writer->data[writer->offset++] = value;

    return 0;
}

int dbus_writer_u32(struct dbus_writer* writer, uint32_t value) {
    if (writer_align(writer, 4) != 0 || writer_need(writer, 4) != 0)
        return -1;

    uint8_t* out = writer->data + writer->offset;

    if (writer->big_endian) {
        out[0] = (uint8_t) (value >> 24);
        out[1] = (uint8_t) (value >> 16);
        out[2] = (uint8_t) (value >> 8);
        out[3] = (uint8_t) value;
    }
    else {
        out[3] = (uint8_t) (value >> 24);
        out[2] = (uint8_t) (value >> 16);
        out[1] = (uint8_t) (value >> 8);
        out[0] = (uint8_t) value;
    }

    writer->offset += 4;

    return 0;
}

int dbus_writer_bytes(struct dbus_writer* writer, const void* data, size_t size) {
    if (size == 0)
        return 0;

    if (data == NULL || writer_need(writer, size) != 0)
        return -1;

    memcpy(writer->data + writer->offset, data, size);

    writer->offset += size;

    return 0;
}

int dbus_writer_string(struct dbus_writer* writer, const char* value) {
    if (value == NULL)
        return -1;

    const size_t length = strlen(value);

    if (length > UINT32_MAX || writer_align(writer, 4) != 0 ||
        dbus_writer_u32(writer, (uint32_t) length) != 0 ||
        dbus_writer_bytes(writer, value, length) != 0 || dbus_writer_u8(writer, 0) != 0)
        return -1;

    return 0;
}

int dbus_writer_signature(struct dbus_writer* writer, const char* value) {
    if (value == NULL)
        return -1;

    const size_t length = strlen(value);

    if (length > 255 || dbus_writer_u8(writer, (uint8_t) length) != 0 ||
        dbus_writer_bytes(writer, value, length) != 0 || dbus_writer_u8(writer, 0) != 0)
        return -1;

    return 0;
}

static int write_field_string(struct dbus_writer* writer, uint8_t code, char type,
                              const char* value) {
    char signature[2] = {type, '\0'};

    if (writer_align(writer, 8) != 0 || dbus_writer_u8(writer, code) != 0 ||
        dbus_writer_signature(writer, signature) != 0 ||
        dbus_writer_string(writer, value) != 0)
        return -1;

    return 0;
}

static int write_field_u32(struct dbus_writer* writer, uint8_t code, uint32_t value) {
    if (writer_align(writer, 8) != 0 || dbus_writer_u8(writer, code) != 0 ||
        dbus_writer_signature(writer, "u") != 0 || dbus_writer_u32(writer, value) != 0)
        return -1;

    return 0;
}

static int write_field_signature(struct dbus_writer* writer, const char* value) {
    if (writer_align(writer, 8) != 0 ||
        dbus_writer_u8(writer, DBUS_FIELD_SIGNATURE) != 0 ||
        dbus_writer_signature(writer, "g") != 0 ||
        dbus_writer_signature(writer, value) != 0)
        return -1;

    return 0;
}

int dbus_message_build(uint8_t* out, size_t capacity, size_t* written, uint8_t type,
                       uint8_t flags, uint32_t serial, const struct dbus_fields* fields,
                       const void* body, uint32_t body_length) {
    if (out == NULL || written == NULL || capacity < DBUS_HEADER_SIZE || serial == 0 ||
        type < DBUS_METHOD_CALL || type > DBUS_SIGNAL)
        return -1;

    memset(out, 0, DBUS_HEADER_SIZE);

    out[0] = 'l';
    out[1] = type;
    out[2] = flags;
    out[3] = 1;

    out[8]  = (uint8_t) serial;
    out[9]  = (uint8_t) (serial >> 8);
    out[10] = (uint8_t) (serial >> 16);
    out[11] = (uint8_t) (serial >> 24);

    struct dbus_writer writer;

    dbus_writer_init(&writer, out, capacity, DBUS_HEADER_SIZE, 0);

    if (fields != NULL) {
        if (fields->path != NULL &&
            write_field_string(&writer, DBUS_FIELD_PATH, 'o', fields->path) != 0)
            return -1;

        if (fields->destination != NULL &&
            write_field_string(&writer, DBUS_FIELD_DESTINATION, 's',
                               fields->destination) != 0)
            return -1;

        if (fields->interface != NULL && write_field_string(&writer, DBUS_FIELD_INTERFACE,
                                                            's', fields->interface) != 0)
            return -1;

        if (fields->member != NULL &&
            write_field_string(&writer, DBUS_FIELD_MEMBER, 's', fields->member) != 0)
            return -1;

        if (fields->error_name != NULL &&
            write_field_string(&writer, DBUS_FIELD_ERROR_NAME, 's', fields->error_name) !=
                0)
            return -1;

        if (fields->reply_serial != 0 &&
            write_field_u32(&writer, DBUS_FIELD_REPLY_SERIAL, fields->reply_serial) != 0)
            return -1;

        if (fields->sender != NULL &&
            write_field_string(&writer, DBUS_FIELD_SENDER, 's', fields->sender) != 0)
            return -1;

        if (fields->signature != NULL && fields->signature[0] != '\0' &&
            write_field_signature(&writer, fields->signature) != 0)
            return -1;

        if (fields->unix_fds != 0 &&
            write_field_u32(&writer, DBUS_FIELD_UNIX_FDS, fields->unix_fds) != 0)
            return -1;
    }

    const uint32_t fields_length = (uint32_t) (writer.offset - DBUS_HEADER_SIZE);

    out[12] = (uint8_t) fields_length;
    out[13] = (uint8_t) (fields_length >> 8);
    out[14] = (uint8_t) (fields_length >> 16);
    out[15] = (uint8_t) (fields_length >> 24);

    if (writer_align(&writer, 8) != 0 ||
        dbus_writer_bytes(&writer, body, body_length) != 0)
        return -1;

    out[4] = (uint8_t) body_length;
    out[5] = (uint8_t) (body_length >> 8);
    out[6] = (uint8_t) (body_length >> 16);
    out[7] = (uint8_t) (body_length >> 24);

    *written = writer.offset;

    return 0;
}
