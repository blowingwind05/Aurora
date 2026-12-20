// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.core

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.security.KeyStore
import java.security.MessageDigest
import java.util.Base64
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/** Length-prefixed components keep account and host identifiers unambiguous. */
class DeviceSecretKey(tailnetId: String?, ownerId: String?, hostId: String) {
    private val components = listOf(tailnetId?.takeUnless { it.isBlank() }.orEmpty(),
        ownerId?.takeUnless { it.isBlank() }.orEmpty(), hostId)
    init { require(hostId.isNotBlank()) }
    internal val storageKey: String by lazy { MessageDigest.getInstance("SHA-256")
        .digest(components.joinToString("") { "${it.length}:$it" }.encodeToByteArray())
        .joinToString("") { "%02x".format(it) } }
    override fun equals(other: Any?) = other is DeviceSecretKey && components == other.components
    override fun hashCode() = components.hashCode()
}

interface UnlockSecretStore {
    fun hasSavedPassword(key: DeviceSecretKey): Boolean
    /** The caller owns the returned UTF-8 bytes and must wipe them. */
    fun loadPassword(key: DeviceSecretKey): ByteArray?
    fun savePassword(key: DeviceSecretKey, password: String, autoUnlockEnabled: Boolean = false)
    fun clearPassword(key: DeviceSecretKey)
    fun autoUnlockEnabled(key: DeviceSecretKey): Boolean
    fun setAutoUnlockEnabled(key: DeviceSecretKey, enabled: Boolean)
}

class InMemoryUnlockSecretStore : UnlockSecretStore {
    private data class Entry(val bytes: ByteArray, val auto: Boolean)
    private val entries = mutableMapOf<DeviceSecretKey, Entry>()
    override fun hasSavedPassword(key: DeviceSecretKey) = entries.containsKey(key)
    override fun loadPassword(key: DeviceSecretKey) = entries[key]?.bytes?.copyOf()
    override fun savePassword(key: DeviceSecretKey, password: String, autoUnlockEnabled: Boolean) {
        require(AuroraNative.Unlock.validSecret(password))
        entries.put(key, Entry(password.encodeToByteArray(), autoUnlockEnabled))?.bytes?.fill(0)
    }
    override fun clearPassword(key: DeviceSecretKey) {
        entries.remove(key)?.bytes?.fill(0)
    }
    override fun autoUnlockEnabled(key: DeviceSecretKey) = entries[key]?.auto == true
    override fun setAutoUnlockEnabled(key: DeviceSecretKey, enabled: Boolean) {
        val entry = entries[key]
        require(!enabled || entry != null)
        if (entry != null) entries[key] = entry.copy(auto = enabled)
    }
}

class AndroidUnlockSecretStore(context: Context) : UnlockSecretStore {
    private val prefs = context.getSharedPreferences("aurora_unlock_secrets", Context.MODE_PRIVATE)
    private val keyStore by lazy { KeyStore.getInstance("AndroidKeyStore").apply { load(null) } }

    private fun encryptionKey(): SecretKey {
        (keyStore.getKey(KEY_ALIAS, null) as? SecretKey)?.let { return it }
        return KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore").run {
            init(KeyGenParameterSpec.Builder(KEY_ALIAS,
                KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setKeySize(256)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                .build())
            generateKey()
        }
    }

    override fun hasSavedPassword(key: DeviceSecretKey) = prefs.contains(key.storageKey)
    override fun autoUnlockEnabled(key: DeviceSecretKey) =
        hasSavedPassword(key) && prefs.getBoolean(key.storageKey + "_auto", false)

    @Synchronized
    override fun savePassword(key: DeviceSecretKey, password: String, autoUnlockEnabled: Boolean) {
        require(AuroraNative.Unlock.validSecret(password))
        val bytes = password.encodeToByteArray()
        try {
            val cipher = Cipher.getInstance(TRANSFORMATION)
            cipher.init(Cipher.ENCRYPT_MODE, encryptionKey())
            cipher.updateAAD(key.storageKey.encodeToByteArray())
            val encrypted = cipher.doFinal(bytes)
            val iv = cipher.iv
            check(iv.size == IV_BYTES)
            val packed = iv + encrypted
            try {
                check(prefs.edit().putString(key.storageKey, Base64.getEncoder().encodeToString(packed))
                    .putBoolean(key.storageKey + "_auto", autoUnlockEnabled).commit())
            } finally {
                encrypted.fill(0)
                packed.fill(0)
                iv.fill(0)
            }
        } finally {
            bytes.fill(0)
        }
    }

    @Synchronized
    override fun loadPassword(key: DeviceSecretKey): ByteArray? {
        val encoded = prefs.getString(key.storageKey, null) ?: return null
        val packed = Base64.getDecoder().decode(encoded)
        try {
            require(packed.size > IV_BYTES + 16)
            val secretKey = keyStore.getKey(KEY_ALIAS, null) as? SecretKey ?: return null
            val cipher = Cipher.getInstance(TRANSFORMATION)
            cipher.init(Cipher.DECRYPT_MODE, secretKey, GCMParameterSpec(128, packed, 0, IV_BYTES))
            cipher.updateAAD(key.storageKey.encodeToByteArray())
            val bytes = cipher.doFinal(packed, IV_BYTES, packed.size - IV_BYTES)
            var valid = false
            try {
                valid = AuroraNative.Unlock.validSecret(bytes)
                return if (valid) bytes else null
            } finally {
                if (!valid) bytes.fill(0)
            }
        } finally {
            packed.fill(0)
        }
    }

    @Synchronized
    override fun clearPassword(key: DeviceSecretKey) {
        check(prefs.edit().remove(key.storageKey).remove(key.storageKey + "_auto").commit())
    }

    @Synchronized
    override fun setAutoUnlockEnabled(key: DeviceSecretKey, enabled: Boolean) {
        require(!enabled || hasSavedPassword(key))
        check(prefs.edit().putBoolean(key.storageKey + "_auto", enabled).commit())
    }

    companion object {
        private const val KEY_ALIAS = "aurora.unlock.aes.v1"
        private const val TRANSFORMATION = "AES/GCM/NoPadding"
        private const val IV_BYTES = 12
    }
}
