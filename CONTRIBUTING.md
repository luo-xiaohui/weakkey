# Contributing to WeakKey

Thank you for your interest in WeakKey!

## Architecture Guardrails
1. **Strict 3-Layer Separation**: `src/core/` (`weakkey_core`) and `src/storage/` (`weakkey_storage`) must remain **100% pure ISO C++20 with zero Qt dependencies** and **zero hardcoded UI language strings**.
2. **Cross-Platform Parity**: Algorithm changes in `src/core/` must be mirrored in `web/src/core/` and verified against `tests/fixtures/golden_v2.json`.
3. **Bilingual Parity**: Every UI string must be added to both English and Simplified Chinese tables in `src/ui/i18n.cpp` and `web/src/i18n/{en,zh}.js` following `spec/i18n-glossary.json`.
4. **Zero Network Footprint**: Do not add network libraries (`Qt6::Network`), telemetry, or external CDN links.

## Running Checks Locally
```bash
# Headless C++20 core & storage tests (no Qt required)
cmake --preset headless-test
cmake --build --preset headless-test -j
ctest --preset headless-test --output-on-failure

# Web algorithm parity tests (Node.js 22+)
node web/tests/parity.test.mjs
node web/tests/flows.test.mjs   # drives a local Chrome
```
