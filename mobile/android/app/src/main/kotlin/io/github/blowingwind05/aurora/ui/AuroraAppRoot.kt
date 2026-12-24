// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.provider.OpenableColumns
import androidx.activity.compose.BackHandler
import androidx.activity.compose.LocalActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBars
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.viewmodel.compose.viewModel
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import io.github.blowingwind05.aurora.model.AuroraDevice
import io.github.blowingwind05.aurora.model.AuroraUiState
import io.github.blowingwind05.aurora.model.BottomTab
import io.github.blowingwind05.aurora.model.MobileView
import io.github.blowingwind05.aurora.model.SheetKind
import io.github.blowingwind05.aurora.model.TouchInputMode
import io.github.blowingwind05.aurora.ui.components.AuroraAvatar
import io.github.blowingwind05.aurora.ui.components.AuroraToastPill
import io.github.blowingwind05.aurora.ui.icons.AuroraIcon
import io.github.blowingwind05.aurora.ui.icons.AuroraIconKind
import io.github.blowingwind05.aurora.ui.icons.TailscaleDotMark
import io.github.blowingwind05.aurora.ui.screens.AboutPage
import io.github.blowingwind05.aurora.ui.screens.AuroraFileScreen
import io.github.blowingwind05.aurora.ui.screens.AuroraPortForwardScreen
import io.github.blowingwind05.aurora.ui.screens.AuroraSheetHost
import io.github.blowingwind05.aurora.ui.screens.AuroraStreamScreen
import io.github.blowingwind05.aurora.ui.screens.AuroraUpdateSheet
import io.github.blowingwind05.aurora.ui.screens.LandscapeStreamOrientation
import io.github.blowingwind05.aurora.ui.screens.ConnectionStatus
import io.github.blowingwind05.aurora.ui.screens.AuroraTerminalScreen
import io.github.blowingwind05.aurora.ui.screens.DevicesPage
import io.github.blowingwind05.aurora.ui.screens.MorePage
import io.github.blowingwind05.aurora.ui.screens.SettingsPage
import io.github.blowingwind05.aurora.ui.screens.SwitchAccountPage
import io.github.blowingwind05.aurora.ui.screens.TailscaleAccountPage
import io.github.blowingwind05.aurora.ui.theme.AuroraColors
import io.github.blowingwind05.aurora.viewmodel.AuroraMobileViewModel

@Composable
fun AuroraAppRoot(
    vm: AuroraMobileViewModel = viewModel(),
) {
    val state by vm.uiState.collectAsState()
    val update by vm.updates.state.collectAsStateWithLifecycle()
    val context = LocalContext.current
    val view = androidx.compose.ui.platform.LocalView.current
    androidx.compose.runtime.SideEffect { vm.streamEngine.outputDisplay = view.display }
    val configuration = LocalConfiguration.current
    val density = LocalDensity.current
    val maxScreenPx = with(density) { maxOf(configuration.screenWidthDp, configuration.screenHeightDp).dp.roundToPx() }
    val minScreenPx = with(density) { minOf(configuration.screenWidthDp, configuration.screenHeightDp).dp.roundToPx() }

    val filePicker = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.GetContent(),
    ) { uri: Uri? ->
        if (MobileView.FileHub.enabled && uri != null) {
            val fileName = queryDisplayName(context, uri) ?: "upload_${System.currentTimeMillis()}.bin"
            vm.uploadFileToHost(uri, fileName)
        }
    }

    BackHandler(
        enabled = state.connectingDesktop != null || state.activeSheet != null || state.currentView != MobileView.Devices,
    ) {
        when {
            state.connectingDesktop != null -> vm.disconnectStream()
            state.activeSheet != null -> vm.closeSheet()
            state.currentView == MobileView.Stream -> vm.openSheet(SheetKind.Disconnect)
            state.currentView == MobileView.Accounts -> vm.navigate(MobileView.Account)
            state.currentView == MobileView.About || state.currentView == MobileView.Settings -> vm.navigate(MobileView.More)
            else -> vm.navigate(MobileView.Devices)
        }
    }

    val openExternalUrl: (String) -> Unit = { url ->
        runCatching {
            context.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        }.onFailure {
            vm.showToast(url)
        }
    }

    val copyAddress: (String) -> Unit = { address ->
        val clipboard = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
        clipboard?.setPrimaryClip(ClipData.newPlainText("Aurora Address", address))
        vm.showToast("已复制：$address")
    }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(AuroraColors.Paper),
    ) {
        val activeSession = state.activeSession
        val pending = state.connectingDesktop
        val showingStream = state.currentView == MobileView.Stream && activeSession != null
        if (pending != null || showingStream) LandscapeStreamOrientation()
        if (pending != null && !showingStream) {
            Box(Modifier.fillMaxSize().background(AuroraColors.StreamStageBg), contentAlignment = Alignment.Center) {
                ConnectionStatus(pending.name, pending.stage, null, vm::disconnectStream)
            }
        } else if (state.currentView == MobileView.Stream && activeSession != null) {
            AuroraStreamScreen(
                state = state,
                session = activeSession,
                streamEngine = vm.streamEngine,
                onSelectDisplay = { vm.selectStreamDisplay(activeSession, it) },
                onAddDisplay = { vm.addStreamDisplay(activeSession) },
                onRemoveDisplay = { vm.removeStreamDisplay(activeSession, it) },
                onUpdateHostVideo = { mode, fps, chroma, hdr ->
                    vm.updateHostVideoConfig(activeSession, maxScreenPx, minScreenPx, mode, fps, chroma, hdr)
                },
                onUpdateHostBitrate = { vm.updateHostBitrateKbps(activeSession.streamEpoch, it) },
                onAdaptiveBitrate = { vm.setAdaptiveBitrate(activeSession.streamEpoch, it) },
                onSessionSafety = { option, value ->
                    vm.updateSessionSafety(activeSession.streamEpoch, activeSession.safetySessionId, option, value)
                },
                onSelectWallpaper = vm::selectDraftWallpaper,
                onImportWallpaper = vm::importCustomWallpapers,
                onRemovePicture = vm::removePicture,
                onSaveWallpaper = vm::savePrivacyWallpaper,
                onUpdateHostInputMode = vm::updateHostInputMode,
                onUpdateHostPhoneAudio = vm::updateHostPhoneAudio,
                onClipboardFocus = vm::streamClipboardFocus,
                onClipboardSync = { vm.setStreamClipboard(activeSession.streamEpoch, it) },
                onToggleVkEditMode = vm::toggleVkEditMode,
                onMoveVkControl = vm::moveVkControl,
                onVkWheelVector = vm::onVkWheelVector,
                onToggleExtendedKeyboard = { vm.toggleExtendedKeyboard(activeSession.streamEpoch) },
                onKeyTap = vm::onKeyTap,
                onDockKey = { vm.sendDockKey(activeSession.streamEpoch, it) },
                onReleaseDesktopKeys = { vm.releaseDesktopKeys(activeSession.streamEpoch) },
                onPhysicalKey = { vk, flags, down -> vm.physicalDesktopKey(activeSession.streamEpoch, vk, flags, down) },
                onSendCtrlAltDel = { hardware -> vm.sendCtrlAltDel(activeSession.streamEpoch, hardware) },
                onSetPrivacyMode = { vm.setPrivacyMode(activeSession.streamEpoch, it) },
                onSendText = vm::sendRemoteText,
                onImeCommit = { vm.commitStreamIme(activeSession.streamEpoch, it) },
                onTouchpadMove = vm::onTouchpadMove,
                onTouchpadClick = vm::onTouchpadClick,
                onTouchpadScroll = vm::onTouchpadScroll,
                onViewportTransform = vm::onViewportTransform,
                onDisconnect = vm::disconnectStream,
                onAutoUnlock = vm::setStreamAutoUnlock,
                onUnlockPassword = { vm.openSheet(SheetKind.UnlockPassword, activeSession.device.id) },
                onManualUnlock = vm::triggerManualUnlock,
            )
        } else {
            val statusTop = WindowInsets.statusBars.asPaddingValues().calculateTopPadding()
            val navBottom = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding()
            val fallbackDevice = state.selectedDevice ?: AuroraDevice(id = "unselected", name = "未选择电脑", online = false)

            Column(modifier = Modifier.fillMaxSize()) {
                Column(
                    modifier = Modifier
                        .weight(1f)
                        .fillMaxWidth()
                        .verticalScroll(rememberScrollState())
                        .padding(
                            top = statusTop + 14.dp,
                            start = 16.dp,
                            end = 16.dp,
                            bottom = 16.dp,
                        ),
                ) {
                    when (state.currentView.visibleDestination) {
                        MobileView.Devices -> DevicesPage(
                            state = state,
                            covers = vm.deviceCovers.collectAsState().value,
                            onOpenUpdate = if (update.version.isNotBlank()) vm.updates::open else null,
                            onRefresh = vm::refreshDevices,
                            onLoginTailscale = vm::signInTailscale,
                            onConnectDevice = { dev ->
                                vm.enterStream(
                                    device = dev,
                                    watchOnly = false,
                                    screenLandscapeW = maxScreenPx,
                                    screenLandscapeH = minScreenPx,
                                )
                            },
                            onDeviceTool = { dev, label ->
                                if (label == "远控桌面") {
                                    vm.enterStream(
                                        device = dev,
                                        watchOnly = false,
                                        screenLandscapeW = maxScreenPx,
                                        screenLandscapeH = minScreenPx,
                                    )
                                } else {
                                    vm.handleDeviceToolClick(dev, label)
                                }
                            },
                            onOpenDeviceMore = { vm.openSheet(SheetKind.DeviceMore, it.id) },
                        )

                        MobileView.Terminal -> AuroraTerminalScreen(
                            state = state,
                            device = fallbackDevice,
                            onBack = { vm.navigate(MobileView.Devices) },
                            onRunCommand = vm::runTerminalCommand,
                            onSendSpecialKey = vm::sendTerminalSpecialKey,
                            onReconnectSession = vm::connectOrResumeTerminal,
                            onClearOutput = vm::clearTerminalOutput,
                        )

                        MobileView.PortForward -> AuroraPortForwardScreen(
                            state = state,
                            device = fallbackDevice,
                            onBack = { vm.navigate(MobileView.Devices) },
                            onCreateTunnel = vm::createPortForward,
                            onStopTunnel = vm::stopPortForward,
                            onOpenLocalBrowser = { port -> openExternalUrl("http://127.0.0.1:$port") },
                            onCopyText = copyAddress,
                        )

                        MobileView.FileHub -> AuroraFileScreen(
                            state = state,
                            device = fallbackDevice,
                            onBack = { vm.navigate(MobileView.Devices) },
                            onPickFileToSend = { filePicker.launch("*/*") },
                            onRefreshRemoteFiles = vm::refreshRemoteFiles,
                        )

                        MobileView.Account -> TailscaleAccountPage(
                            state = state,
                            onRefresh = vm::refreshAccountStatus,
                            onOpenAccounts = { vm.navigate(MobileView.Accounts) },
                            onCopyAddress = copyAddress,
                            onOpenLogout = { vm.openSheet(SheetKind.Logout) },
                            onLoginTailscale = vm::signInTailscale,
                        )

                        MobileView.Accounts -> SwitchAccountPage(
                            state = state,
                            onBack = { vm.navigate(MobileView.Account) },
                            onSelectAccount = vm::switchAccount,
                            onOpenAddAccount = { vm.openSheet(SheetKind.AddAccount) },
                        )

                        MobileView.More -> MorePage(
                            state = state,
                            onNavigate = { vm.navigate(it) },
                            onCycleDefaultInput = {
                                val next = if (state.defaultInputMode == TouchInputMode.Touchpad) {
                                    TouchInputMode.DirectTouch
                                } else {
                                    TouchInputMode.Touchpad
                                }
                                vm.setDefaultInputMode(next)
                            },
                            onToggleHwLowLatency = vm::setLowLatencyHwDecode,
                            updateVersion = update.version,
                            onCheckUpdate = {
                                if (update.version.isBlank()) vm.checkUpdates() else vm.updates.open()
                            },
                            onOpenUrl = openExternalUrl,
                            onOpenFeedback = { vm.openSheet(SheetKind.Feedback) },
                        )

                        MobileView.Settings -> SettingsPage(
                            state = state,
                            onBack = { vm.navigate(MobileView.More) },
                            onVideo = vm::setDefaultVideo,
                            onInput = vm::setDefaultInputMode,
                            onToggleHwLowLatency = vm::setLowLatencyHwDecode,
                        )

                        MobileView.About -> AboutPage(
                            onBack = { vm.navigate(MobileView.More) },
                            onOpenUrl = openExternalUrl,
                        )

                        MobileView.Stream -> Unit
                    }
                }

                HorizontalDivider(thickness = 1.dp, color = AuroraColors.Line)
                Row(
                    horizontalArrangement = Arrangement.spacedBy(4.dp),
                    modifier = Modifier
                        .fillMaxWidth()
                        .background(AuroraColors.White)
                        .padding(
                            start = 12.dp,
                            end = 12.dp,
                            top = 5.dp,
                            bottom = 5.dp + navBottom,
                        ),
                ) {
                    val activeTab = BottomTab.activeFor(state.currentView)
                    BottomTab.entries.forEach { tab ->
                        val isSelected = tab == activeTab
                        val itemColor = if (isSelected) AuroraColors.Blue else AuroraColors.Muted
                        Column(
                            horizontalAlignment = Alignment.CenterHorizontally,
                            verticalArrangement = Arrangement.Center,
                            modifier = Modifier
                                .weight(1f)
                                .heightIn(min = 48.dp)
                                .clip(RoundedCornerShape(8.dp))
                                .semantics { selected = isSelected }
                                .clickable(role = Role.Tab) {
                                    when (tab) {
                                        BottomTab.Devices -> vm.navigate(MobileView.Devices)
                                        BottomTab.Account -> vm.navigate(MobileView.Account)
                                        BottomTab.More -> vm.navigate(MobileView.More)
                                    }
                                },
                        ) {
                            when (tab) {
                                BottomTab.Devices -> AuroraIcon(
                                    kind = AuroraIconKind.Monitor,
                                    tint = itemColor,
                                    size = 26.dp,
                                )

                                BottomTab.Account -> {
                                    val acct = state.activeAccount
                                    val preview = state.startup.preview
                                    if (state.startup.pendingIdentity && preview != null) {
                                        AuroraAvatar(preview.name.take(1), 26.dp, 13.sp, cachedKey = preview.avatarKey)
                                    } else if (!state.startup.pendingIdentity && state.signedIn && acct != null) {
                                        AuroraAvatar(
                                            initial = acct.initial,
                                            avatarUrl = acct.avatarUrl,
                                            size = 26.dp,
                                            fontSize = 13.sp,
                                        )
                                    } else {
                                        TailscaleDotMark(size = 26.dp)
                                    }
                                }

                                BottomTab.More -> AuroraIcon(
                                    kind = AuroraIconKind.Menu,
                                    tint = itemColor,
                                    size = 26.dp,
                                )
                            }
                            Spacer(modifier = Modifier.height(1.dp))
                            Text(
                                text = tab.title,
                                color = itemColor,
                                fontSize = 11.sp, lineHeight = 14.sp,
                                fontWeight = if (isSelected) FontWeight.SemiBold else FontWeight.Normal,
                            )
                        }
                    }
                }
            }
        }

        AuroraSheetHost(
            state = state,
            onDismiss = vm::closeSheet,
            onOpenSheet = vm::openSheet,
            onNavigateTool = { dev, view -> vm.navigate(view, dev.id) },
            onCopyAddress = copyAddress,
            onRequestPower = vm::requestPowerConfirmation,
            onConfirmPower = vm::confirmPowerAction,
            onSelectDraftWallpaper = vm::selectDraftWallpaper,
            onImportWallpaper = vm::importCustomWallpapers,
            onRemovePicture = vm::removePicture,
            onSaveWallpaper = vm::savePrivacyWallpaper,
            onConfirmDisconnect = vm::disconnectStream,
            onConfirmAddAccount = vm::confirmAddAccount,
            onConfirmLogout = vm::confirmLogout,
            onOpenExternalUrl = openExternalUrl,
            onSaveUnlock = vm::saveUnlockPassword,
            onClearUnlock = vm::clearUnlockPassword,
        )

        val toastText = state.toastMessage
        if (update.visible && update.version.isNotBlank() && !showingStream && pending == null && state.activeSheet == null) {
            androidx.compose.runtime.LaunchedEffect(update.version) { vm.updates.presented(update.version) }
            val activity = LocalActivity.current
            AuroraUpdateSheet(
                update = update,
                message = toastText,
                onDismiss = vm.updates::dismiss,
                onDownload = vm.updates::download,
                onCancel = vm.updates::cancel,
                onInstall = { activity?.let { vm.updates.install(it) } },
            )
        } else if (!toastText.isNullOrBlank()) {
            val navBottom = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding()
            AuroraToastPill(
                message = toastText,
                modifier = Modifier
                    .align(Alignment.BottomCenter)
                    .padding(bottom = 72.dp + navBottom, start = 16.dp, end = 16.dp),
            )
        }
    }
}

private fun queryDisplayName(context: Context, uri: Uri): String? = runCatching {
    context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { cursor ->
        if (cursor.moveToFirst()) cursor.getString(0) else null
    }
}.getOrNull()
