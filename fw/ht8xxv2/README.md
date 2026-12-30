# HT8xxV2 line adapter

From the repository root, with the ARM hard-float cross compiler installed:

```sh
sh fw/setup-tinyalsa.sh
make -C fw/ht8xxv2
```

The script verifies the archive in `fw/dl/` and unpacks TinyALSA under
`tinyalsa/` at the repository root. Rerunning it preserves the compiled library. To fetch it during
full setup, use `HT8XXV2=1 sh fw/setup.sh`. Other boards skip this download.

To use your own clean checkout, run
`make -C fw/ht8xxv2 TINYALSA_SRC=/absolute/path/to/tinyalsa`.
Without a pinned tree the build still looks for a sibling checkout next to
v90d. Use a separate source tree per architecture because TinyALSA builds
its objects in place.
