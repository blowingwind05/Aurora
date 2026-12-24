// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.ui.DiagnosticOverlay
import androidx.compose.foundation.layout.Box
import android.content.Intent
import android.hardware.input.InputManager
import android.view.KeyEvent
import android.view.MotionEvent
import android.net.Uri
import android.content.pm.PackageManager
import androidx.compose.ui.graphics.toArgb
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.core.content.ContextCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.repeatOnLifecycle
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.filterNotNull
import kotlinx.coroutines.launch
import io.github.blowingwind05.aurora.ui.AuroraAppRoot
import io.github.blowingwind05.aurora.ui.theme.AuroraMobileTheme
import io.github.blowingwind05.aurora.viewmodel.AuroraMobileViewModel

class MainActivity : ComponentActivity() {
    private val viewModel: AuroraMobileViewModel by viewModels()

    private val localNetworkLauncher = registerForActivityResult(
        ActivityResultContracts.RequestMultiplePermissions()
    ) { grants ->
        TraceLog.event("app", "local_access", "allowed" to grants.values.any { it })
        if (grants.values.any { it }) {
            viewModel.onLocalAccessGranted()
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        TraceLog.event("app", "create", "restored" to (savedInstanceState != null))
        super.onCreate(savedInstanceState)
        enableEdgeToEdge(
            statusBarStyle = SystemBarStyle.light(AuroraColors.Clear.toArgb(), AuroraColors.Clear.toArgb()),
            navigationBarStyle = SystemBarStyle.light(AuroraColors.White.toArgb(), AuroraColors.NavigationBarDark.toArgb()),
        )
        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.RESUMED) {
                launch { viewModel.updates.receiveResults(this@MainActivity) }
                viewModel.uiState.map { it.browserLoginUrl }.filterNotNull().collect { url ->
                    TraceLog.event("login", "open_browser")
                    viewModel.consumeBrowserLoginUrl()
                    try {
                        startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)))
                    } catch (_: android.content.ActivityNotFoundException) {
                        TraceLog.event("login", "browser_missing")
                        viewModel.showToast("无法打开浏览器，请安装浏览器后重试")
                    }
                }
            }
        }
        requestLocalNetworkAccessIfNeeded()
        setContent {
            AuroraMobileTheme {
                Box {
                    AuroraAppRoot(vm = viewModel)
                    if (BuildConfig.DIAGNOSTICS) DiagnosticOverlay()
                }
            }
        }
    }

    private val inputManager by lazy { getSystemService(InputManager::class.java)!! }
    private val gamepad get() = viewModel.streamEngine.gamepad
    private var resumed = false

    override fun dispatchKeyEvent(event: KeyEvent): Boolean =
        (resumed && gamepad.dispatch(event)) || super.dispatchKeyEvent(event)

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean =
        (resumed && gamepad.dispatch(event)) || super.dispatchGenericMotionEvent(event)

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (resumed) viewModel.onStreamWindowFocus(hasFocus)
        if (resumed) gamepad.focus(hasFocus)
    }

    override fun onResume() {
        super.onResume()
        resumed = true
        inputManager.registerInputDeviceListener(gamepad, null)
        gamepad.focus(hasWindowFocus())
        TraceLog.event("app", "resume")
        viewModel.onAppResumed()
        viewModel.onStreamWindowFocus(hasWindowFocus())
    }

    override fun onPause() {
        TraceLog.event("app", "pause")
        resumed = false
        gamepad.focus(false)
        inputManager.unregisterInputDeviceListener(gamepad)
        viewModel.onAppPaused()
        super.onPause()
    }

    private fun requestLocalNetworkAccessIfNeeded() {
        if (Build.VERSION.SDK_INT >= 37) {
            val localNetPerm = "android.permission.ACCESS_LOCAL_NETWORK"
            if (ContextCompat.checkSelfPermission(this, localNetPerm) != PackageManager.PERMISSION_GRANTED) {
                runCatching { localNetworkLauncher.launch(arrayOf(localNetPerm)) }
            }
        }
    }
}
