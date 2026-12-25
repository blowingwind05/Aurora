// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.update

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.PackageInstaller
import android.content.pm.PackageInstaller.SessionParams
import android.os.Build
import io.github.blowingwind05.aurora.diagnostics.TraceLog
import io.github.blowingwind05.aurora.network.AuroraUpdateChecker.ReleaseInfo
import java.io.File
import java.io.InputStream
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext

// Android delivers both the confirmation intent and the final result to the same
// explicit, non-exported receiver. Only the resumed activity opens system UI.
class UpdateStatusReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val id = intent.getIntExtra(PackageInstaller.EXTRA_SESSION_ID, -1)
        if (id >= 0 && intent.action == context.packageName + ".INSTALL_UPDATE") {
            results.trySend(intent)
        }
    }

    internal companion object {
        val results = Channel<Intent>(Channel.BUFFERED)
    }
}

internal class ApkInstaller(private val context: Context) {
    private val installer get() = context.packageManager.packageInstaller
    private val downloader = AssetDownloader()

    fun canInstall() = context.packageManager.canRequestPackageInstalls()

    fun abandon(id: Int) {
        runCatching { installer.abandonSession(id) }
            .onFailure { TraceLog.fault("update", "abandon", it) }
    }

    fun removeInterruptedDownloads() {
        // Only our own unfinished updates. A committed session may still be waiting
        // for the Android confirmation UI after the process was restarted.
        context.cacheDir.listFiles { _, name -> name.startsWith("aurora-update-") && name.endsWith(".zst") }
            ?.forEach { it.delete() }
        installer.mySessions.filter {
            it.appPackageName == context.packageName &&
                (Build.VERSION.SDK_INT < 29 || !it.isCommitted)
        }.forEach { abandon(it.sessionId) }
    }

    fun cancelNetwork() = downloader.cancel()

    private fun installedApk(): File? = context.applicationInfo.let { info ->
        if (info.splitSourceDirs.isNullOrEmpty()) info.sourceDir?.let(::File) else null
    }

    suspend fun select(release: ReleaseInfo) = withContext(Dispatchers.IO) {
        selectUpdate(release, installedApk()) { ensureActive() }
    }

    suspend fun stage(release: ReleaseInfo, created: (Int?) -> Unit, progress: (Int) -> Unit) =
        withContext(Dispatchers.IO) {
            val patch = release.patch
            val active = { ensureActive() }
            var partial: Int? = null
            fun writeSession(input: InputStream, report: (Int) -> Unit) {
                active()
                val params = SessionParams(SessionParams.MODE_FULL_INSTALL).apply {
                    setAppPackageName(context.packageName)
                    setSize(release.size)
                    if (Build.VERSION.SDK_INT >= 31) setRequireUserAction(SessionParams.USER_ACTION_REQUIRED)
                }
                val id = installer.createSession(params)
                partial = id
                created(id)
                installer.openSession(id).use { session ->
                    session.openWrite("base.apk", 0, release.size).use { output ->
                        transferApk(input, output, release.size, release.sha256, active, report)
                        active()
                        session.fsync(output)
                    }
                }
            }

            if (patch == null) {
                downloader.fetch(release, active) { input ->
                    // Abandon the previous attempt only on retry. The controller
                    // owns the last session on failure or cancellation.
                    partial?.let { abandon(it); created(null) }
                    partial = null
                    writeSession(input, progress)
                }
            } else {
                val base = installedApk() ?: throw InvalidApk()
                withVerifiedPatch(context.cacheDir, release, active, progress, downloader::fetch) { file ->
                    restoreApk(base, file) { input ->
                        writeSession(input) { progress(75 + it / 4) }
                    }
                }
            }
        }

    fun commit(id: Int) {
        val intent = Intent(context, UpdateStatusReceiver::class.java)
            .setAction(context.packageName + ".INSTALL_UPDATE")
        val mutable = if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0
        val callback = PendingIntent.getBroadcast(context, id, intent, PendingIntent.FLAG_UPDATE_CURRENT or mutable)
        installer.openSession(id).use { it.commit(callback.intentSender) }
    }
}
