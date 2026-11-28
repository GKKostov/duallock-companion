package com.duallock.companion

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.bluetooth.*
import android.bluetooth.le.AdvertiseCallback
import android.bluetooth.le.AdvertiseData
import android.bluetooth.le.AdvertiseSettings
import android.bluetooth.le.BluetoothLeAdvertiser
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.BatteryManager
import android.os.Build
import android.os.IBinder
import android.os.ParcelUuid
import android.util.Log
import androidx.core.app.NotificationCompat
import androidx.localbroadcastmanager.content.LocalBroadcastManager
import java.nio.ByteBuffer
import java.nio.ByteOrder

class BleGattServerService : Service() {

    companion object {
        private const val TAG = "DualLock-GATT"
        const val CHANNEL_ID   = "DualLockChannel"
        const val NOTIF_ID     = 1

        // Incoming intent actions
        const val ACTION_LOCK_NOW = "com.duallock.action.LOCK_NOW"
        const val ACTION_STOP     = "com.duallock.action.STOP"
    }

    private var gattServer: BluetoothGattServer? = null
    private var advertiser: BluetoothLeAdvertiser? = null
    private var connectedDevice: BluetoothDevice? = null
    private var pongChar: BluetoothGattCharacteristic? = null

    /** Set to true when user presses Lock Now; sent in the very next PONG. */
    @Volatile private var lockNowPending = false

    // ── GATT Server Callback ──────────────────────────────────────────────────

    private val gattCallback = object : BluetoothGattServerCallback() {

        override fun onConnectionStateChange(device: BluetoothDevice, status: Int, newState: Int) {
            if (newState == BluetoothProfile.STATE_CONNECTED) {
                Log.i(TAG, "Central connected: ${device.address}")
                connectedDevice = device
                broadcast(GattProfile.STATE_CONNECTED)
                updateNotification(GattProfile.STATE_CONNECTED)
            } else {
                Log.i(TAG, "Central disconnected: ${device.address}")
                if (connectedDevice?.address == device.address) {
                    connectedDevice = null
                }
                broadcast(GattProfile.STATE_ADVERTISING)
                updateNotification(GattProfile.STATE_ADVERTISING)
            }
        }

        override fun onCharacteristicWriteRequest(
            device: BluetoothDevice,
            requestId: Int,
            characteristic: BluetoothGattCharacteristic,
            preparedWrite: Boolean,
            responseNeeded: Boolean,
            offset: Int,
            value: ByteArray
        ) {
            if (characteristic.uuid == GattProfile.PING_CHAR_UUID && value.size >= 8) {
                val buf = ByteBuffer.wrap(value).order(ByteOrder.LITTLE_ENDIAN)
                val seq = buf.int
                Log.d(TAG, "← PING seq=$seq")

                // Reply with PONG notification
                sendPong(device, seq)

                // Notify MainActivity for live display
                LocalBroadcastManager.getInstance(this@BleGattServerService)
                    .sendBroadcast(Intent(GattProfile.ACTION_PING_RECEIVED)
                        .putExtra(GattProfile.EXTRA_SEQ, seq))
            }

            if (responseNeeded) {
                gattServer?.sendResponse(device, requestId,
                    BluetoothGatt.GATT_SUCCESS, 0, null)
            }
        }

        override fun onDescriptorWriteRequest(
            device: BluetoothDevice,
            requestId: Int,
            descriptor: BluetoothGattDescriptor,
            preparedWrite: Boolean,
            responseNeeded: Boolean,
            offset: Int,
            value: ByteArray
        ) {
            Log.d(TAG, "CCC descriptor write: ${value.toHex()}")
            if (responseNeeded) {
                gattServer?.sendResponse(device, requestId,
                    BluetoothGatt.GATT_SUCCESS, 0, null)
            }
        }
    }

    // ── PONG sender ───────────────────────────────────────────────────────────

    private fun sendPong(device: BluetoothDevice, echoSeq: Int) {
        val status: Byte = if (lockNowPending) {
            lockNowPending = false
            Log.w(TAG, "→ PONG LOCK_NOW to ${device.address}")
            GattProfile.STATUS_LOCK_NOW
        } else {
            GattProfile.STATUS_OK
        }

        val battery = getBatteryLevel()
        val data = ByteBuffer.allocate(6).order(ByteOrder.LITTLE_ENDIAN).apply {
            putInt(echoSeq)
            put(status)
            put(battery.toByte())
        }.array()

        pongChar?.let { char ->
            @Suppress("DEPRECATION")
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                gattServer?.notifyCharacteristicChanged(device, char, false, data)
            } else {
                char.value = data
                gattServer?.notifyCharacteristicChanged(device, char, false)
            }
            Log.d(TAG, "→ PONG seq=$echoSeq status=$status bat=$battery%")
        }
    }

    private fun getBatteryLevel(): Int {
        val bm = getSystemService(BATTERY_SERVICE) as BatteryManager
        return bm.getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY).coerceIn(0, 100)
    }

    // ── Advertising ───────────────────────────────────────────────────────────

    private val advertiseCallback = object : AdvertiseCallback() {
        override fun onStartSuccess(settingsInEffect: AdvertiseSettings?) {
            Log.i(TAG, "BLE advertising started: ${GattProfile.DEVICE_NAME}")
            broadcast(GattProfile.STATE_ADVERTISING)
            updateNotification(GattProfile.STATE_ADVERTISING)
        }
        override fun onStartFailure(errorCode: Int) {
            Log.e(TAG, "BLE advertising failed: error=$errorCode")
        }
    }

    private fun startAdvertising() {
        val btAdapter = (getSystemService(BLUETOOTH_SERVICE) as BluetoothManager).adapter
        btAdapter.name = GattProfile.DEVICE_NAME
        advertiser = btAdapter.bluetoothLeAdvertiser

        val settings = AdvertiseSettings.Builder()
            .setAdvertiseMode(AdvertiseSettings.ADVERTISE_MODE_LOW_LATENCY)
            .setConnectable(true)
            .setTimeout(0) // advertise indefinitely
            .setTxPowerLevel(AdvertiseSettings.ADVERTISE_TX_POWER_HIGH)
            .build()

        val data = AdvertiseData.Builder()
            .setIncludeDeviceName(false)
            .addServiceUuid(ParcelUuid(GattProfile.SERVICE_UUID))
            .build()

        val scanResponse = AdvertiseData.Builder()
            .setIncludeDeviceName(true)
            .build()

        advertiser?.startAdvertising(settings, data, scanResponse, advertiseCallback)
    }

    private fun stopAdvertising() {
        try { advertiser?.stopAdvertising(advertiseCallback) } catch (_: Exception) {}
    }

    // ── GATT Server setup ─────────────────────────────────────────────────────

    private fun startGattServer() {
        val btManager = getSystemService(BLUETOOTH_SERVICE) as BluetoothManager
        gattServer = btManager.openGattServer(this, gattCallback)

        val service = BluetoothGattService(
            GattProfile.SERVICE_UUID,
            BluetoothGattService.SERVICE_TYPE_PRIMARY
        )

        // PING: Windows writes here every 1s
        val pingCharacteristic = BluetoothGattCharacteristic(
            GattProfile.PING_CHAR_UUID,
            BluetoothGattCharacteristic.PROPERTY_WRITE or
                    BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE,
            BluetoothGattCharacteristic.PERMISSION_WRITE
        )

        // PONG: Phone notifies Windows
        val pongCharacteristic = BluetoothGattCharacteristic(
            GattProfile.PONG_CHAR_UUID,
            BluetoothGattCharacteristic.PROPERTY_NOTIFY or
                    BluetoothGattCharacteristic.PROPERTY_READ,
            BluetoothGattCharacteristic.PERMISSION_READ
        )
        // CCC descriptor required for notifications
        val cccDescriptor = BluetoothGattDescriptor(
            GattProfile.CCC_DESCRIPTOR_UUID,
            BluetoothGattDescriptor.PERMISSION_READ or BluetoothGattDescriptor.PERMISSION_WRITE
        )
        pongCharacteristic.addDescriptor(cccDescriptor)

        service.addCharacteristic(pingCharacteristic)
        service.addCharacteristic(pongCharacteristic)
        gattServer?.addService(service)
        pongChar = pongCharacteristic

        Log.i(TAG, "GATT server started. Service UUID: ${GattProfile.SERVICE_UUID}")
    }

    // ── Service lifecycle ─────────────────────────────────────────────────────

    override fun onCreate() {
        super.onCreate()
        createNotificationChannel()
        startForeground(NOTIF_ID, buildNotification(GattProfile.STATE_ADVERTISING))
        startGattServer()
        startAdvertising()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_LOCK_NOW -> {
                Log.w(TAG, "Lock Now requested via intent")
                lockNowPending = true
                connectedDevice?.let { dev ->
                    sendPong(dev, -1)
                }
            }
            ACTION_STOP -> {
                Log.i(TAG, "Stop requested")
                stopSelf()
            }
        }
        return START_STICKY
    }

    override fun onDestroy() {
        stopAdvertising()
        gattServer?.close()
        gattServer = null
        broadcast(GattProfile.STATE_INACTIVE)
        Log.i(TAG, "GATT server stopped")
        super.onDestroy()
    }

    override fun onBind(intent: Intent?): IBinder? = null

    // ── LocalBroadcast helper ─────────────────────────────────────────────────

    private fun broadcast(state: String) {
        LocalBroadcastManager.getInstance(this)
            .sendBroadcast(Intent(GattProfile.ACTION_STATE_CHANGED)
                .putExtra(GattProfile.EXTRA_STATE, state))
    }

    // ── Foreground Notification ───────────────────────────────────────────────

    private fun createNotificationChannel() {
        val channel = NotificationChannel(
            CHANNEL_ID,
            "DualLock Presence",
            NotificationManager.IMPORTANCE_LOW
        ).apply {
            description = "BLE PING/PONG presence monitoring"
        }
        (getSystemService(NOTIFICATION_SERVICE) as NotificationManager)
            .createNotificationChannel(channel)
    }

    private fun buildNotification(state: String): Notification {
        val activityIntent = PendingIntent.getActivity(
            this, 0, Intent(this, MainActivity::class.java),
            PendingIntent.FLAG_IMMUTABLE
        )
        val stopIntent = PendingIntent.getService(
            this, 1,
            Intent(this, BleGattServerService::class.java).apply { action = ACTION_STOP },
            PendingIntent.FLAG_IMMUTABLE
        )

        val (icon, text) = when (state) {
            GattProfile.STATE_CONNECTED   -> Pair("🟢", "Laptop connected — monitoring active")
            GattProfile.STATE_ADVERTISING -> Pair("🟡", "Advertising — waiting for laptop")
            else                           -> Pair("⚫", "Inactive")
        }

        return NotificationCompat.Builder(this, CHANNEL_ID)
            .setContentTitle("$icon DualLock Presence")
            .setContentText(text)
            .setSmallIcon(android.R.drawable.ic_lock_lock)
            .setContentIntent(activityIntent)
            .addAction(android.R.drawable.ic_menu_close_clear_cancel, "Stop", stopIntent)
            .setOngoing(true)
            .setForegroundServiceBehavior(NotificationCompat.FOREGROUND_SERVICE_IMMEDIATE)
            .build()
    }

    private fun updateNotification(state: String) {
        (getSystemService(NOTIFICATION_SERVICE) as NotificationManager)
            .notify(NOTIF_ID, buildNotification(state))
    }

    // ── Utils ─────────────────────────────────────────────────────────────────

    private fun ByteArray.toHex(): String = joinToString("") { "%02x".format(it) }
}
