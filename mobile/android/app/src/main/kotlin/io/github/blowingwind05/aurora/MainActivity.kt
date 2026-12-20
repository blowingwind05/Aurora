// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora

import android.content.Intent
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
        if (grants.values.any { it }) {
            viewModel.refreshDevices()
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge(
            statusBarStyle = SystemBarStyle.light(AuroraColors.Clear.toArgb(), AuroraColors.Clear.toArgb()),
            navigationBarStyle = SystemBarStyle.light(AuroraColors.White.toArgb(), AuroraColors.NavigationBarDark.toArgb()),
        )
        lifecycleScope.launch {
            repeatOnLifecycle(Lifecycle.State.RESUMED) {
                viewModel.uiState.map { it.browserLoginUrl }.filterNotNull().collect { url ->
                    viewModel.consumeBrowserLoginUrl()
                    try {
                        startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)))
                    } catch (_: android.content.ActivityNotFoundException) {
                        viewModel.showToast("无法打开浏览器，请安装浏览器后重试")
                    }
                }
            }
        }
        requestLocalNetworkAccessIfNeeded()
        setContent {
            AuroraMobileTheme {
                AuroraAppRoot(vm = viewModel)
            }
        }
    }

    override fun onResume() {
        super.onResume()
        viewModel.onAppResumed()
    }

    override fun onPause() {
        viewModel.onAppPaused()
        super.onPause()
    }

    private fun requestLocalNetworkAccessIfNeeded() {
        if (Build.VERSION.SDK_INT >= 36) {
            val localNetPerm = "android.permission.ACCESS_LOCAL_NETWORK"
            if (ContextCompat.checkSelfPermission(this, localNetPerm) != PackageManager.PERMISSION_GRANTED) {
                runCatching { localNetworkLauncher.launch(arrayOf(localNetPerm)) }
            }
        }
    }
}
