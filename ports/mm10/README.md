# MM10 title profile package

This directory adds an independent MM10 identity and CNT analysis profile. It is intentionally additive: extract this directory over the existing project; it does not replace shared compiler/runtime code or the user's newer Patch 24 changes.

## Contents

- `mm10.yml` — MM10 DOL, title/TMD identity, guest memory constants, AOT paths, and DLC content inventory.
- `function_map.txt` — MM10-only function names and entry addresses.
- `cnt_hook_map.json` — machine-readable seven-entry CNT map, call-site references, observed argument registers, confidence, and unresolved items.
- `CNT_HOOK_MAP.md` — human-readable review of the reverse-engineered CNT ABI candidates and integration boundary.
- `verify_profile.py` — host-side verifier for DOL identity, TMD identity, APP sizes/SHA-1, executable hook addresses, and direct-call references.

## Verify

From the project root, run:

```sh
python3 ports/mm10/verify_profile.py
```

The verifier validates the TMD record structure and APP content hashes. It does **not** perform Nintendo certificate-chain or RSA signature verification.

## What this does not do

This is a Phase 4 profile/mapping deliverable, not an integrated MM10 runtime patch. It does not register MM10 hooks in `NativeRuntimeSession`, add an MM10 PPC hook bridge, alter the 3DS menu, or make MM10 bootable. The next implementation work is the MM10-specific bridge and host tests; launcher integration follows after both title profiles are wired.
