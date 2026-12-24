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
import java.io.IOException
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import okhttp3.Call
import okhttp3.OkHttpClient
import okhttp3.Request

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
    @Volatile private var call: Call? = null

    fun canInstall() = context.packageManager.canRequestPackageInstalls()

    fun abandon(id: Int) {
        runCatching { installer.abandonSession(id) }
            .onFailure { TraceLog.fault("update", "abandon", it) }
    }

    fun removeInterruptedDownloads() {
        // Only our own unfinished updates. A committed session may still be waiting
        // for the Android confirmation UI after the process was restarted.
        installer.mySessions.filter {
            it.appPackageName == context.packageName &&
                (Build.VERSION.SDK_INT < 29 || !it.isCommitted)
        }.forEach { abandon(it.sessionId) }
    }

    fun cancelNetwork() = call?.cancel()

    suspend fun stage(release: ReleaseInfo, created: (Int) -> Unit, progress: (Int) -> Unit) =
        withContext(Dispatchers.IO) {
            val request = Request.Builder().url(release.url).header("Accept-Encoding", "identity").build()
            val transfer = client.newCall(request)
            call = transfer
            try {
                ensureActive()
                transfer.execute().use { response ->
                    if (response.code != 200) throw IOException("HTTP ${response.code}")
                    val body = response.body ?: throw InvalidApk()
                    if (body.contentLength() >= 0 && body.contentLength() != release.size) throw InvalidApk()
                    val params = SessionParams(SessionParams.MODE_FULL_INSTALL).apply {
                        setAppPackageName(context.packageName)
                        setSize(release.size)
                        if (Build.VERSION.SDK_INT >= 31) setRequireUserAction(SessionParams.USER_ACTION_REQUIRED)
                    }
                    val id = installer.createSession(params)
                    created(id)
                    installer.openSession(id).use { session ->
                        session.openWrite("base.apk", 0, release.size).use { output ->
                            transferApk(body.byteStream(), output, release.size, release.sha256) {
                                ensureActive()
                                progress(it)
                            }
                            session.fsync(output)
                        }
                    }
                }
            } finally {
                call = null
            }
        }

    fun commit(id: Int) {
        val intent = Intent(context, UpdateStatusReceiver::class.java)
            .setAction(context.packageName + ".INSTALL_UPDATE")
        val mutable = if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0
        val callback = PendingIntent.getBroadcast(context, id, intent, PendingIntent.FLAG_UPDATE_CURRENT or mutable)
        installer.openSession(id).use { it.commit(callback.intentSender) }
    }

    private companion object {
        val client by lazy {
            OkHttpClient.Builder().followSslRedirects(false).readTimeout(45, TimeUnit.SECONDS).build()
        }
    }
}
