# DoIP UDS Project

A small C-based DoIP and UDS protocol stack demo.

## Build

```sh
make clean
make
```

## Run

```sh
./doip_uds_server
```

The server listens on DoIP port `13400`.

## Notes

- DoIP vehicle identification, routing activation, alive check, and diagnostic message paths are implemented.
- UDS includes basic handlers for `0x10`, `0x22`, and `0x3E`.
- TCP DoIP packets are buffered and split by header payload length to handle partial packets and sticky packets.
