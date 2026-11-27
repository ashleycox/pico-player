#pragma once

// Per-device local TLS certificate management.
//
// These functions generate, store, and serve a private local root CA plus an
// HTTPS server certificate for the current hostname/IP. They are intentionally
// small and self-contained so the browser microphone feature does not require a
// shared private key baked into the firmware image.

#include <Arduino.h>
#include <IPAddress.h>

// Creates missing certificate material and regenerates the leaf cert when the IP changes.
bool ensureLocalTlsMaterial(const String &hostname, const IPAddress &ip, String &error);

// Loads the generated HTTPS server certificate and private key as PEM strings.
bool loadLocalTlsServer(String &certPem, String &keyPem, String &error);

// Loads the generated local root certificate as a PEM string for non-iOS clients.
bool loadLocalRootCert(String &rootPem, String &error);

// Builds an iOS/iPadOS configuration profile containing the generated root cert.
bool buildLocalTlsProfile(String &profile, String &error);
