# SDI test programs

Hand-written M80 test programs for the Cromemco SDI graphics card.
No period SDI software survived in any archive, so this is our own
verification corpus (see [`SDI_CARD.md`](../../../SDI_CARD.md) §14).
Each program is short and eyeball-verifiable; together they exercise
every SDI feature in step with the S1-S8 implementation phases.

The programs are based on the worked Examples 1-6 in Chapter 2 of the
*Cromemco SDI Graphics Interface Manual*
(`Cromemco\manual\...` in the asset tree).

| Program        | Phase | Proves |
|----------------|-------|--------|
| `SDISTAT.MAC`  | S1    | Card answers on ports 80-83; status port 82h scan-timing bits cycle. |
| `SDIBARS.MAC`  | S3    | Colour map + nybble-48K buffer render a 16-colour bar pattern. *(TODO)* |
| `SDIHIRE.MAC`  | S5    | Bit-mapped 48K high-res checkerboard. *(TODO)* |
| `SDIFILL.MAC`  | S6    | Auto-fill "repeat pixel to the left" solid bands. *(TODO)* |
| `SDIDUAL.MAC`  | S7    | Dual-resolution control area. *(TODO)* |
| `SDIWIN.MAC`   | S8    | Two-buffer window mode. *(TODO)* |

## SDISTAT (S1)

Reads port 82h 256 times and prints each status byte as hex, 16 per
line. Status low nybble = `ODD HG VS VG`. A changing stream proves the
card's wall-clock scan-timing generator runs even under a zero-cost
poll loop.

### At the monitor (no CP/M needed)

The S1 acceptance check runs entirely at the power-on monitor with the
`sditest` profile:

```
cpmemu --profile sditest
MON> CARDS          # lists "Cromemco SDI  ports: 80-83 ..."
MON> OUTP 82 E1     # E=1 (on), S=1 (48K), F=0 (nybble)
MON> INP 82         # repeat - values change (VG/HG toggle)
```

### On CP/M

Assemble + run on a Cromemco CP/M 2.2 image with `SDI = on`
(see the `cromemco-sdi` profile). Build via CPMEMUTK:

```
python CPMFMT.PY SDISTAT.MAC
M80 =SDISTAT
L80 SDISTAT,SDISTAT/N/E
SDISTAT
```
