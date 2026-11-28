package com.duallock.companion

import android.Manifest
import android.bluetooth.BluetoothManager
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.*
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.scale
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.content.ContextCompat
import androidx.localbroadcastmanager.content.LocalBroadcastManager

class MainActivity : ComponentActivity() {

    // ── Compose state ─────────────────────────────────────────────────────────
    private var connState by mutableStateOf(GattProfile.STATE_INACTIVE)
    private var pingCount by mutableStateOf(0)
    private var lastSeq   by mutableStateOf(-1)
    private var svcRunning by mutableStateOf(false)

    // ── BroadcastReceiver (service → activity) ────────────────────────────────
    private val receiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context, intent: Intent) {
            when (intent.action) {
                GattProfile.ACTION_STATE_CHANGED -> {
                    connState  = intent.getStringExtra(GattProfile.EXTRA_STATE)
                        ?: GattProfile.STATE_INACTIVE
                    svcRunning = connState != GattProfile.STATE_INACTIVE
                }
                GattProfile.ACTION_PING_RECEIVED -> {
                    lastSeq = intent.getIntExtra(GattProfile.EXTRA_SEQ, 0)
                    pingCount++
                }
            }
        }
    }

    // ── Permission launcher ───────────────────────────────────────────────────
    private val permLauncher = registerForActivityResult(
        ActivityResultContracts.RequestMultiplePermissions()
    ) { results ->
        if (results.values.all { it }) {
            startGattService()
        }
    }

    // ── Lifecycle ─────────────────────────────────────────────────────────────
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        val filter = IntentFilter().apply {
            addAction(GattProfile.ACTION_STATE_CHANGED)
            addAction(GattProfile.ACTION_PING_RECEIVED)
        }
        LocalBroadcastManager.getInstance(this).registerReceiver(receiver, filter)

        setContent {
            DualLockTheme {
                Surface(
                    modifier = Modifier.fillMaxSize(),
                    color = Color(0xFF0A0A14)
                ) {
                    MainScreen(
                        state       = connState,
                        pingCount   = pingCount,
                        lastSeq     = lastSeq,
                        svcRunning  = svcRunning,
                        onToggle    = { if (svcRunning) stopGattService() else requestAndStart() },
                        onLockNow   = { sendLockNow() }
                    )
                }
            }
        }
    }

    override fun onDestroy() {
        LocalBroadcastManager.getInstance(this).unregisterReceiver(receiver)
        super.onDestroy()
    }

    // ── Bluetooth checks ──────────────────────────────────────────────────────
    private fun isBluetoothEnabled(): Boolean {
        val btManager = getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager
        return btManager.adapter?.isEnabled == true
    }

    private fun requiredPermissions(): Array<String> {
        val perms = mutableListOf(
            Manifest.permission.BLUETOOTH_ADVERTISE,
            Manifest.permission.BLUETOOTH_CONNECT
        )
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            perms += Manifest.permission.POST_NOTIFICATIONS
        }
        return perms.toTypedArray()
    }

    private fun hasPermissions() = requiredPermissions().all {
        ContextCompat.checkSelfPermission(this, it) == PackageManager.PERMISSION_GRANTED
    }

    // ── Service control ───────────────────────────────────────────────────────
    private fun requestAndStart() {
        if (!isBluetoothEnabled()) {
            // Show snackbar — in hackathon demo, we just log
            return
        }
        if (hasPermissions()) {
            startGattService()
        } else {
            permLauncher.launch(requiredPermissions())
        }
    }

    private fun startGattService() {
        val intent = Intent(this, BleGattServerService::class.java)
        startForegroundService(intent)
        svcRunning = true
        connState  = GattProfile.STATE_ADVERTISING
    }

    private fun stopGattService() {
        startService(Intent(this, BleGattServerService::class.java).apply {
            action = BleGattServerService.ACTION_STOP
        })
        svcRunning = false
        connState  = GattProfile.STATE_INACTIVE
        pingCount  = 0
        lastSeq    = -1
    }

    private fun sendLockNow() {
        startService(Intent(this, BleGattServerService::class.java).apply {
            action = BleGattServerService.ACTION_LOCK_NOW
        })
    }
}

// ── Compose UI ────────────────────────────────────────────────────────────────

@Composable
fun DualLockTheme(content: @Composable () -> Unit) {
    MaterialTheme(
        colorScheme = darkColorScheme(
            primary   = Color(0xFF4FC3F7),
            secondary = Color(0xFF80DEEA),
            surface   = Color(0xFF12121E)
        ),
        content = content
    )
}

@Composable
fun MainScreen(
    state: String,
    pingCount: Int,
    lastSeq: Int,
    svcRunning: Boolean,
    onToggle: () -> Unit,
    onLockNow: () -> Unit
) {
    val dotColor by animateColorAsState(
        targetValue = when (state) {
            GattProfile.STATE_CONNECTED   -> Color(0xFF00E676)
            GattProfile.STATE_ADVERTISING -> Color(0xFFFFD740)
            else                           -> Color(0xFF616161)
        },
        animationSpec = tween(500), label = "dotColor"
    )

    // Pulsing animation while advertising
    val infiniteTransition = rememberInfiniteTransition(label = "pulse")
    val pulse by infiniteTransition.animateFloat(
        initialValue = 1f, targetValue = 1.18f,
        animationSpec = infiniteRepeatable(
            tween(900, easing = FastOutSlowInEasing),
            repeatMode = RepeatMode.Reverse
        ),
        label = "pulse"
    )
    val dotScale = if (state == GattProfile.STATE_ADVERTISING) pulse else 1f

    Column(
        modifier = Modifier
            .fillMaxSize()
            .padding(horizontal = 24.dp, vertical = 48.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.SpaceBetween
    ) {
        // ── Header ────────────────────────────────────────────────────────────
        Column(horizontalAlignment = Alignment.CenterHorizontally) {
            Text("🔐 DualLock",
                fontSize = 32.sp, fontWeight = FontWeight.ExtraBold,
                color = Color(0xFF4FC3F7))
            Spacer(Modifier.height(4.dp))
            Text("Companion App",
                fontSize = 14.sp, color = Color.White.copy(alpha = 0.5f))
        }

        // ── Status card ───────────────────────────────────────────────────────
        Card(
            modifier = Modifier.fillMaxWidth(),
            shape = RoundedCornerShape(20.dp),
            colors = CardDefaults.cardColors(containerColor = Color(0x1AFFFFFF))
        ) {
            Column(
                modifier = Modifier.padding(28.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.spacedBy(16.dp)
            ) {
                // Status dot
                Box(
                    modifier = Modifier
                        .size(72.dp)
                        .scale(dotScale)
                        .clip(CircleShape)
                        .background(dotColor.copy(alpha = 0.18f)),
                    contentAlignment = Alignment.Center
                ) {
                    Box(
                        modifier = Modifier
                            .size(36.dp)
                            .clip(CircleShape)
                            .background(dotColor)
                    )
                }

                // Status text
                val headline = when (state) {
                    GattProfile.STATE_CONNECTED   -> "CONNECTED"
                    GattProfile.STATE_ADVERTISING -> "ADVERTISING"
                    else                           -> "INACTIVE"
                }
                val sub = when (state) {
                    GattProfile.STATE_CONNECTED   -> "Laptop is monitoring your presence"
                    GattProfile.STATE_ADVERTISING -> "Waiting for laptop to connect…"
                    else                           -> "Tap Start Presence to begin"
                }

                Text(headline, fontSize = 22.sp, fontWeight = FontWeight.Bold,
                    color = dotColor)
                Text(sub, fontSize = 14.sp, color = Color.White.copy(alpha = 0.65f),
                    textAlign = TextAlign.Center)

                // Live stats when connected
                if (state == GattProfile.STATE_CONNECTED) {
                    HorizontalDivider(color = Color.White.copy(alpha = 0.1f))
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceEvenly
                    ) {
                        StatChip("PINGs", "$pingCount")
                        StatChip("Last seq", "#$lastSeq")
                    }
                }
            }
        }

        // ── Buttons ───────────────────────────────────────────────────────────
        Column(
            verticalArrangement = Arrangement.spacedBy(14.dp),
            modifier = Modifier.fillMaxWidth()
        ) {
            // Lock Now — only shown when connected
            if (state == GattProfile.STATE_CONNECTED) {
                Button(
                    onClick = onLockNow,
                    modifier = Modifier
                        .fillMaxWidth()
                        .height(68.dp),
                    shape = RoundedCornerShape(16.dp),
                    colors = ButtonDefaults.buttonColors(containerColor = Color(0xFFD32F2F))
                ) {
                    Text("🔒  LOCK WORKSTATION NOW",
                        fontSize = 19.sp, fontWeight = FontWeight.ExtraBold,
                        color = Color.White)
                }
            }

            // Start / Stop
            Button(
                onClick = onToggle,
                modifier = Modifier
                    .fillMaxWidth()
                    .height(56.dp),
                shape = RoundedCornerShape(14.dp),
                colors = ButtonDefaults.buttonColors(
                    containerColor = if (svcRunning) Color(0xFF37474F) else Color(0xFF1565C0)
                )
            ) {
                Text(
                    if (svcRunning) "⏹  Stop Presence" else "▶  Start Presence",
                    fontSize = 17.sp, fontWeight = FontWeight.SemiBold
                )
            }
        }

        // ── Footer ────────────────────────────────────────────────────────────
        Text(
            "Dual-Factor: NFC Card + Phone Proximity\nSamsung S25 Ultra • Android 15",
            fontSize = 11.sp,
            color = Color.White.copy(alpha = 0.35f),
            textAlign = TextAlign.Center
        )
    }
}

@Composable
fun StatChip(label: String, value: String) {
    Column(horizontalAlignment = Alignment.CenterHorizontally) {
        Text(value, fontSize = 20.sp, fontWeight = FontWeight.Bold,
            color = Color(0xFF4FC3F7))
        Text(label, fontSize = 11.sp, color = Color.White.copy(alpha = 0.5f))
    }
}
