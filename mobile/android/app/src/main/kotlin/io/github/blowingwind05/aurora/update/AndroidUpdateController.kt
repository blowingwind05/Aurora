// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.update

import android.app.Activity
import android.app.Application
import android.content.Intent
import android.content.pm.PackageInstaller
import android.net.Uri
import android.provider.Settings
import androidx.core.content.IntentCompat
import io.github.blowingwind05.aurora.BuildConfig
import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.network.AuroraUpdateChecker
import io.github.blowingwind05.aurora.network.AuroraUpdateChecker.ReleaseInfo
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.*
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.Json

data class UpdateUiState(
    val version: String = "", val notes: String = "", val size: Long = 0,
    val visible: Boolean = false, val checking: Boolean = false, val progress: Int = -1,
    val installing: Boolean = false, val needsPermission: Boolean = false,
)

class AndroidUpdateController(
    app: Application,
    private val scope: CoroutineScope,
    streaming: Flow<Boolean>,
    private val checking: (Boolean) -> Unit,
    private val notify: (String) -> Unit,
) {
    private val prefs = app.getSharedPreferences("app-update", 0)
    private val apk = ApkInstaller(app)
    private val foreground = MutableStateFlow(false)
    private val busy = streaming.distinctUntilChanged().stateIn(scope, SharingStarted.Eagerly, false)
    private val ui = MutableStateFlow(UpdateUiState())
    val state = ui.asStateFlow()
    private var release: ReleaseInfo? = null
    private var manual = false
    private var transfer: Job? = null
    private var readyId: Int? = null
    private var lastCheck = 0L
    private val initialized = scope.async(Dispatchers.IO) {
        runCatching { apk.removeInterruptedDownloads() }
            .onFailure { TraceLog.fault("update", "cleanup", it) }
        if (prefs.getInt("build", -1) == BuildConfig.VERSION_CODE) {
            lastCheck = prefs.getLong("checked", 0)
            prefs.getString("release", null)?.let { runCatching { Json.decodeFromString<ReleaseInfo>(it) }.getOrNull()?.let { apk.select(it) } }
        } else null
    }

    init {
        scope.launch {
            initialized.await()?.let { setRelease(it) }
            combine(foreground, busy) { active, inSession -> active && !inSession }
                .distinctUntilChanged().collectLatest { idle ->
                    if (!idle) return@collectLatest
                    if (!ui.value.visible && shouldPresent(ui.value.version, seen(), false)) open()
                    while (isActive) {
                        delay(untilNextCheck(lastCheck, System.currentTimeMillis()))
                        check(false)
                        delay(CHECK_INTERVAL)
                    }
                }
        }
    }

    private fun seen() = prefs.getStringSet("shownVersions", emptySet()).orEmpty()

    // Count only a sheet actually presented by Compose, not a background response.
    fun presented(version: String) {
        if (version.isNotEmpty() && version == ui.value.version && version !in seen()) {
            prefs.edit().putStringSet("shownVersions", seen() + version).apply()
        }
    }

    fun resume() {
        foreground.value = true
        if (readyId != null) ui.update { it.copy(needsPermission = !apk.canInstall()) }
    }

    fun pause() { foreground.value = false }
    fun open() { if (release != null) ui.update { it.copy(visible = true) } }
    fun dismiss() { ui.update { it.copy(visible = false) } }

    private fun setRelease(next: ReleaseInfo) {
        release = next
        ui.update { it.copy(version = next.version, notes = next.notes, size = next.patch?.size ?: next.size) }
    }

    fun check(user: Boolean = true) {
        if (ui.value.progress >= 0 || ui.value.visible) {
            if (user) open()
            return
        }
        manual = manual || user
        if (ui.value.checking) {
            if (user) checking(true)
            return
        }
        ui.update { it.copy(checking = true) }
        if (user) checking(true)
        scope.launch {
            try {
                initialized.await()
                val result = AuroraUpdateChecker.query(BuildConfig.VERSION_NAME)
                lastCheck = System.currentTimeMillis()
                val next = result.release?.let { apk.select(it) }
                TraceLog.event("update", "check", "result" to result.message)
                if (next != null || result.message == AuroraUpdateChecker.UP_TO_DATE) {
                    prefs.edit().putInt("build", BuildConfig.VERSION_CODE).putLong("checked", lastCheck)
                        .putString("release", next?.let { Json.encodeToString(it) }).apply()
                }
                if (ui.value.progress >= 0 || ui.value.visible) return@launch
                if (next != null) {
                    setRelease(next)
                    if (foreground.value && !busy.value && shouldPresent(next.version, seen(), manual)) open()
                } else {
                    if (result.message == AuroraUpdateChecker.UP_TO_DATE) {
                        release = null
                        ui.value = UpdateUiState()
                    }
                    if (manual) notify(result.message)
                }
            } finally {
                manual = false
                checking(false)
                ui.update { it.copy(checking = false) }
            }
        }
    }

    fun download() {
        val info = release ?: return
        if (transfer?.isActive == true || ui.value.progress >= 0) return
        ui.update { it.copy(progress = 0) }
        transfer = scope.launch {
            var staged: Int? = null
            try {
                apk.stage(info, { staged = it }) { percent -> ui.update { it.copy(progress = percent) } }
                val permission = !apk.canInstall()
                readyId = staged
                staged = null
                ui.update { it.copy(progress = 100, needsPermission = permission) }
                TraceLog.event("update", "verified", "version" to info.version)
            } catch (error: Exception) {
                ui.update { it.copy(progress = -1) }
                if (!isActive) return@launch
                TraceLog.fault("update", "download", error)
                notify(if (error is InvalidApk) "安装包校验失败，请重新下载" else "下载更新失败，请重试")
            } finally {
                staged?.let { apk.abandon(it) }
            }
        }
    }

    fun cancel() {
        transfer?.cancel()
        apk.cancelNetwork()
        if (!ui.value.installing) readyId?.let { apk.abandon(it); readyId = null }
        if (!ui.value.installing) ui.update { it.copy(progress = -1, needsPermission = false) }
    }

    fun install(activity: Activity) {
        val id = readyId ?: return
        if (ui.value.installing || busy.value) return
        if (!apk.canInstall()) {
            val intent = Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + activity.packageName))
            runCatching { activity.startActivity(intent) }.onFailure { notify("请在系统设置中允许 Aurora 安装应用") }
            return
        }
        ui.update { it.copy(installing = true, needsPermission = false) }
        try {
            apk.commit(id)
        } catch (error: Exception) {
            TraceLog.fault("update", "commit", error)
            installationFailed("无法启动安装，请重试")
        }
    }

    private fun installationFailed(message: String) {
        ui.update { it.copy(installing = false) }
        cancel()
        notify(message)
    }

    suspend fun receiveResults(activity: Activity) {
        for (intent in UpdateStatusReceiver.results) {
            if (intent.getIntExtra(PackageInstaller.EXTRA_SESSION_ID, -1) != readyId) continue
            val status = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE)
            TraceLog.event("update", "install", "status" to status)
            when (status) {
                PackageInstaller.STATUS_PENDING_USER_ACTION -> {
                    val confirmation = IntentCompat.getParcelableExtra(intent, Intent.EXTRA_INTENT, Intent::class.java)
                    runCatching { activity.startActivity(requireNotNull(confirmation)) }
                        .onFailure { installationFailed("无法打开系统安装确认，请重试") }
                }
                PackageInstaller.STATUS_SUCCESS -> {
                    readyId = null
                    release = null
                    ui.value = UpdateUiState()
                }
                PackageInstaller.STATUS_FAILURE_ABORTED -> installationFailed("已取消安装")
                PackageInstaller.STATUS_FAILURE_STORAGE -> installationFailed("存储空间不足")
                PackageInstaller.STATUS_FAILURE_CONFLICT -> installationFailed("无法覆盖安装，请检查应用签名")
                PackageInstaller.STATUS_FAILURE_BLOCKED -> installationFailed("系统阻止了安装，请检查安装权限")
                else -> installationFailed("安装失败（$status），请重试")
            }
        }
    }
}
