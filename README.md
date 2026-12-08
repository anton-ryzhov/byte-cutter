# byte-cutter

Splits a byte stream into separate files and/or stdout according to slice
definitions given on the command line. The input is processed as a stream:
all outputs are opened up front, then each chunk read from the input is
distributed to the outputs that need it.

```
cat input | byte-cutter :0x10 header.bin 0x10: body.bin
```


## Build

Requires a C11 compiler and a POSIX system.

```
make
make install              # installs to /usr/local/bin
# or
make install PREFIX=~/.local
```


## Usage

```
byte-cutter [OPTIONS] CUT [FILE] [CUT [FILE]]...
```

Arguments after the options are `CUT FILE` pairs:

- A `CUT` selects a range of input bytes.
- The `FILE` that follows it is where that range is written.
- If the last `CUT` has no `FILE`, its range is written to stdout.
- With an even number of arguments nothing is written to stdout.


### Options

| Option                    | Description                       |
| ---                       | ---                               |
| `--input FILE`, `-i FILE` | Read from `FILE` instead of stdin |
| `--help`                  | Print the usage text and exit     |


### Cut syntax

Offsets follow Python slice semantics and are written in decimal or in hex
with a `0x` prefix (case-insensitive).

| Cut              | Selects                                             |
| ---              | ---                                                 |
| `start:end`      | bytes from `start` (inclusive) to `end` (exclusive) |
| `start:`         | bytes from `start` to the end of the input          |
| `:end`           | bytes from the beginning up to `end`                |
| `:`              | the whole input                                     |
| `start:,:length` | `length` bytes beginning at `start`                 |


## Examples

Split a file into a 16-byte header and the rest:

```
cat input | byte-cutter :0x10 header.bin 0x10: body.bin
```

Take 50 bytes starting at offset 100 into a file, and the first 4 bytes into stdout:

```
cat input | byte-cutter 100:,:50 part.bin :4 > magic.bin
```

Read from a file instead of stdin:

```
byte-cutter -i input :4 > magic.bin
```

Ranges may overlap, so the same bytes can go to several outputs:

```
byte-cutter -i input 0:100 first.bin 50:150 second.bin
```


## Behavior

- Arguments are validated before any file is created, so a typo in a cut does
  not truncate existing files.
- Output files are created or truncated even if their range turns out to be
  empty, for example when the input is shorter than `start`.
- Reading stops as soon as every range has been satisfied. For example,
  `byte-cutter :16 header.bin` on a huge input reads only the first block,
  and the process writing to the pipe may receive `SIGPIPE`.
- If stdout is closed early by the reader, writing to it stops silently and
  the other outputs are still completed.
- Errors are reported on stderr and the exit status is 1.


## License

MIT, see [LICENSE](LICENSE).
