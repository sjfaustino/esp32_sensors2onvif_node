// Copied from esp32_sensors2onvif, lib/sensorcam/cam_x25519.h, at commit e46fa12, with its names changed. Keep the two the same.
// X25519 key agreement (RFC 7748), for pairing sensor nodes: the hub and a node each combine their own private key with
// the other's public key and arrive at the same secret, which someone listening to the radio cannot work out.
// After the public-domain TweetNaCl. It is slow, tens of milliseconds on an ESP32, and runs only when pairing.
#pragma once
#include <stdint.h>

const int NP_X25519_LEN = 32;
void npX25519(uint8_t out[NP_X25519_LEN], const uint8_t scalar[NP_X25519_LEN], const uint8_t point[NP_X25519_LEN]);
void npX25519Public(uint8_t out[NP_X25519_LEN], const uint8_t privateKey[NP_X25519_LEN]);
