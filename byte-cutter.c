#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define READ_BUFFER_SIZE (64 * 1024)
#define UNBOUNDED UINT64_MAX

static const char usage[] =
    "Usage: byte-cutter [OPTIONS] CUT [FILE] [CUT [FILE]]...\n"
    "\n"
    "Splits the input into byte ranges and writes each range to its own output.\n"
    "The input is standard input unless --input is given.\n"
    "\n"
    "Each CUT selects a range of input bytes and may be followed by a file name.\n"
    "A final CUT without a file name is written to standard output.\n"
    "Ranges may overlap.\n"
    "\n"
    "CUT syntax (python slice semantics, offsets are decimal or 0x-prefixed hex):\n"
    "  start:end           bytes from start (inclusive) to end (exclusive)\n"
    "  start:              bytes from start to the end of input\n"
    "  :end                bytes from the beginning up to end\n"
    "  start:,:length      length bytes beginning at start\n"
    "Slices are chained with commas, each one applies to the result of the previous one.\n"
    "\n"
    "Options:\n"
    "  -i, --input FILE    read from FILE instead of standard input\n"
    "  --help              show this help and exit\n"
    "  --                  treat all following arguments as cuts and file names\n"
    "\n"
    "Examples:\n"
    "  cat input | byte-cutter :0x10 header.bin 0x10: body.bin\n"
    "  cat input | byte-cutter 100:,:50 part.bin :4 > magic.bin\n"
    "  byte-cutter -i input :4 > magic.bin\n";

typedef struct {
    uint64_t start;
    uint64_t end;
} Range;

typedef struct {
    Range range;
    const char *path;
    FILE *stream;
    bool done;
} Output;

static uint64_t saturating_add(uint64_t left, uint64_t right)
{
    return left > UINT64_MAX - right ? UINT64_MAX : left + right;
}

static uint64_t minimum(uint64_t left, uint64_t right)
{
    return left < right ? left : right;
}

static uint64_t maximum(uint64_t left, uint64_t right)
{
    return left > right ? left : right;
}

static int digit_value(char character)
{
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f') {
        return character - 'a' + 10;
    }
    if (character >= 'A' && character <= 'F') {
        return character - 'A' + 10;
    }
    return -1;
}

static bool parse_optional_number(const char **cursor, bool *present, uint64_t *value)
{
    const char *text = *cursor;
    uint64_t base = 10;
    bool has_prefix = text[0] == '0' && (text[1] == 'x' || text[1] == 'X');
    if (has_prefix) {
        base = 16;
        text += 2;
    }

    const char *digits_begin = text;
    uint64_t result = 0;
    for (;;) {
        int digit = digit_value(*text);
        if (digit < 0 || (uint64_t)digit >= base) {
            break;
        }
        if (result > (UINT64_MAX - (uint64_t)digit) / base) {
            return false;
        }
        result = result * base + (uint64_t)digit;
        text++;
    }

    *present = text != digits_begin;
    if (has_prefix && !*present) {
        return false;
    }
    *value = result;
    *cursor = text;
    return true;
}

static void apply_slice(Range *range, uint64_t first, bool has_second, uint64_t second)
{
    uint64_t base = range->start;
    range->start = saturating_add(base, first);
    if (has_second) {
        range->end = minimum(range->end, saturating_add(base, second));
    }
}

static bool parse_range(const char *text, Range *range)
{
    range->start = 0;
    range->end = UNBOUNDED;
    for (;;) {
        bool has_first = false;
        bool has_second = false;
        uint64_t first = 0;
        uint64_t second = 0;
        if (!parse_optional_number(&text, &has_first, &first)) {
            return false;
        }
        if (*text != ':') {
            return false;
        }
        text++;
        if (!parse_optional_number(&text, &has_second, &second)) {
            return false;
        }
        apply_slice(range, has_first ? first : 0, has_second, second);
        if (*text == '\0') {
            return true;
        }
        if (*text != ',') {
            return false;
        }
        text++;
    }
}

static const char *output_name(const Output *output)
{
    return output->path != NULL ? output->path : "stdout";
}

static void report_output_error(const Output *output, const char *action)
{
    fprintf(stderr, "byte-cutter: cannot %s '%s': %s\n", action, output_name(output), strerror(errno));
}

static bool open_output(Output *output)
{
    if (output->path == NULL) {
        output->stream = stdout;
        return true;
    }
    output->stream = fopen(output->path, "wb");
    if (output->stream == NULL) {
        report_output_error(output, "open");
        return false;
    }
    return true;
}

static bool finish_output(Output *output)
{
    output->done = true;
    if (output->path == NULL) {
        if (fflush(output->stream) != 0 && errno != EPIPE) {
            report_output_error(output, "write");
            return false;
        }
        return true;
    }
    if (fclose(output->stream) != 0) {
        report_output_error(output, "write");
        return false;
    }
    return true;
}

static bool write_output(Output *output, const unsigned char *data, size_t length)
{
    if (fwrite(data, 1, length, output->stream) == length) {
        return true;
    }
    if (output->path == NULL && errno == EPIPE) {
        output->done = true;
        return true;
    }
    report_output_error(output, "write");
    return false;
}

static bool feed_output(Output *output, const unsigned char *chunk, size_t chunk_length, uint64_t chunk_offset)
{
    uint64_t chunk_end = chunk_offset + chunk_length;
    if (output->range.start < chunk_end && output->range.end > chunk_offset) {
        uint64_t from = maximum(output->range.start, chunk_offset) - chunk_offset;
        uint64_t to = minimum(output->range.end, chunk_end) - chunk_offset;
        if (!write_output(output, chunk + from, (size_t)(to - from))) {
            return false;
        }
    }
    if (!output->done && output->range.end <= chunk_end) {
        return finish_output(output);
    }
    return true;
}

int main(int argument_count, char **arguments)
{
    char **positionals = arguments;
    size_t positional_count = 0;
    const char *input_path = NULL;
    bool options_ended = false;

    for (int i = 1; i < argument_count; i++) {
        const char *argument = arguments[i];
        if (options_ended) {
            positionals[positional_count++] = arguments[i];
        } else if (strcmp(argument, "--") == 0) {
            options_ended = true;
        } else if (strcmp(argument, "--help") == 0) {
            fputs(usage, stdout);
            return EXIT_SUCCESS;
        } else if (strcmp(argument, "--input") == 0 || strcmp(argument, "-i") == 0) {
            if (i + 1 >= argument_count) {
                fprintf(stderr, "byte-cutter: option '%s' requires a value\n", argument);
                return EXIT_FAILURE;
            }
            if (input_path != NULL) {
                fputs("byte-cutter: input specified more than once\n", stderr);
                return EXIT_FAILURE;
            }
            i++;
            input_path = arguments[i];
        } else {
            positionals[positional_count++] = arguments[i];
        }
    }

    if (positional_count == 0) {
        fputs(usage, stdout);
        return EXIT_FAILURE;
    }

    signal(SIGPIPE, SIG_IGN);

    size_t output_count = (positional_count + 1) / 2;
    Output *outputs = calloc(output_count, sizeof *outputs);
    if (outputs == NULL) {
        fputs("byte-cutter: out of memory\n", stderr);
        return EXIT_FAILURE;
    }

    for (size_t i = 0; i < output_count; i++) {
        size_t definition_index = 2 * i;
        size_t path_index = definition_index + 1;
        const char *definition = positionals[definition_index];
        if (!parse_range(definition, &outputs[i].range)) {
            fprintf(stderr, "byte-cutter: invalid cut definition '%s'\n", definition);
            return EXIT_FAILURE;
        }
        outputs[i].path = path_index < positional_count ? positionals[path_index] : NULL;
    }

    const char *input_name = input_path != NULL ? input_path : "stdin";
    int input_descriptor = STDIN_FILENO;
    if (input_path != NULL) {
        input_descriptor = open(input_path, O_RDONLY);
        if (input_descriptor < 0) {
            fprintf(stderr, "byte-cutter: cannot open '%s': %s\n", input_path, strerror(errno));
            return EXIT_FAILURE;
        }
    }

    for (size_t i = 0; i < output_count; i++) {
        if (!open_output(&outputs[i])) {
            return EXIT_FAILURE;
        }
    }

    size_t active_count = 0;
    for (size_t i = 0; i < output_count; i++) {
        if (outputs[i].range.start >= outputs[i].range.end) {
            if (!finish_output(&outputs[i])) {
                return EXIT_FAILURE;
            }
        } else {
            active_count++;
        }
    }

    static unsigned char buffer[READ_BUFFER_SIZE];
    uint64_t chunk_offset = 0;
    while (active_count > 0) {
        ssize_t bytes_read = read(input_descriptor, buffer, sizeof buffer);
        if (bytes_read < 0) {
            if (errno == EINTR) {
                continue;
            }
            fprintf(stderr, "byte-cutter: cannot read '%s': %s\n", input_name, strerror(errno));
            return EXIT_FAILURE;
        }
        if (bytes_read == 0) {
            break;
        }
        for (size_t i = 0; i < output_count; i++) {
            if (outputs[i].done) {
                continue;
            }
            if (!feed_output(&outputs[i], buffer, (size_t)bytes_read, chunk_offset)) {
                return EXIT_FAILURE;
            }
            if (outputs[i].done) {
                active_count--;
            }
        }
        chunk_offset += (uint64_t)bytes_read;
    }

    for (size_t i = 0; i < output_count; i++) {
        if (!outputs[i].done && !finish_output(&outputs[i])) {
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}
