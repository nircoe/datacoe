#!/usr/bin/env python3
# Prints a new random save key as C++ code. Run it once and keep the key, saves made with another key can't be read.
import secrets

key = secrets.token_bytes(32)

print("constexpr datacoe::encryption_key SAVE_KEY = {")
for i in range(0, len(key), 8):
    print("    " + ", ".join(f"0x{byte:02X}" for byte in key[i:i + 8]) + ",")
print("};")
