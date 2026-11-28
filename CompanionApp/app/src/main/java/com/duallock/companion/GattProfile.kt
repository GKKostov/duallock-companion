package com.duallock.companion

import java.util.UUID

/**
 * DualLock GATT Profile constants.
 * Must match exactly between Android app and Windows Python bridge.
 */
object GattProfile {

    // ── Service & Characteristic UUIDs ────────────────────────────────────────
    val SERVICE_UUID: UUID = UUID.fromString("4a4b0001-1234-5678-abcd-ef0123456789")

    /** Windows → Phone: PING write (WriteWithoutResponse) */
    val PING_CHAR_UUID: UUID = UUID.fromString("4a4b0002-1234-5678-abcd-ef0123456789")

    /** Phone → Windows: PONG notification */
    val PONG_CHAR_UUID: UUID = UUID.fromString("4a4b0003-1234-5678-abcd-ef0123456789")

    /** Client Characteristic Configuration Descriptor (standard UUID) */
    val CCC_DESCRIPTOR_UUID: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")

    // ── Advertisement name ────────────────────────────────────────────────────
    const val DEVICE_NAME = "DualLock"

    // ── PONG status byte values ───────────────────────────────────────────────
    const val STATUS_OK: Byte        = 0x00  // Normal heartbeat
    const val STATUS_LOCK_NOW: Byte  = 0x01  // User pressed Lock Now

    // ── PING packet layout (8 bytes, little-endian) ───────────────────────────
    // [0..3] uint32 sequence number
    // [4..7] uint32 timestamp_ms (low 32 bits of System.currentTimeMillis)

    // ── PONG packet layout (6 bytes, little-endian) ───────────────────────────
    // [0..3] uint32 echo sequence number
    // [4]    uint8  status  (STATUS_OK | STATUS_LOCK_NOW)
    // [5]    uint8  battery level 0-100

    // ── LocalBroadcast actions (MainActivity ↔ BleGattServerService) ──────────
    const val ACTION_STATE_CHANGED  = "com.duallock.STATE_CHANGED"
    const val ACTION_PING_RECEIVED  = "com.duallock.PING_RECEIVED"

    const val EXTRA_STATE           = "state"
    const val EXTRA_SEQ             = "seq"

    // ── Connection states ─────────────────────────────────────────────────────
    const val STATE_ADVERTISING  = "ADVERTISING"
    const val STATE_CONNECTED    = "CONNECTED"
    const val STATE_INACTIVE     = "INACTIVE"
}
