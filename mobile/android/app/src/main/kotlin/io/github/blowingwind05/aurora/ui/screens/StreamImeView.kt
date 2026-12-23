// SPDX-License-Identifier: GPL-3.0-only
package io.github.blowingwind05.aurora.ui.screens

import android.content.ClipboardManager
import android.content.Context
import android.graphics.Rect
import android.text.InputType
import android.text.Selection
import android.view.KeyEvent
import android.view.View
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import android.view.inputmethod.InputMethodManager
import io.github.blowingwind05.aurora.media.StreamIme

/** Focus target for the system IME, with no drawn editor or remote text history. */
internal class StreamImeView(context: Context, private val submit: (String) -> Boolean) : View(context) {
    private val manager = context.getSystemService(InputMethodManager::class.java)
    private var connection: Connection? = null
    private var disposed = false

    init {
        isFocusable = true
        isFocusableInTouchMode = true
        isSaveEnabled = false
        importantForAutofill = IMPORTANT_FOR_AUTOFILL_NO
        importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_NO
    }

    override fun onCheckIsTextEditor() = !disposed

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        post {
            if (!disposed && isAttachedToWindow && hasWindowFocus() && requestFocus()) {
                manager?.showSoftInput(this, 0)
            }
        }
    }

    override fun onCreateInputConnection(outAttrs: EditorInfo): InputConnection? {
        if (disposed || !isFocused || !hasWindowFocus()) return null
        reset()
        outAttrs.inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_MULTI_LINE
        outAttrs.imeOptions = EditorInfo.IME_ACTION_NONE or EditorInfo.IME_FLAG_NO_ENTER_ACTION or
            EditorInfo.IME_FLAG_NO_EXTRACT_UI or EditorInfo.IME_FLAG_NO_FULLSCREEN or
            EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
        // A neutral local anchor keeps backspace enabled even when the IME
        // sees no preedit. It is never submitted or populated from the host.
        outAttrs.initialSelStart = 1
        outAttrs.initialSelEnd = 1
        return Connection().also {
            connection = it
            it.sync()
        }
    }

    private fun reset() {
        val old = connection
        connection = null
        old?.closeConnection()
    }

    private fun hideIfActive() {
        val token = windowToken ?: return
        if (isFocused || manager?.isActive(this) == true) manager?.hideSoftInputFromWindow(token, 0)
    }

    override fun onFocusChanged(gainFocus: Boolean, direction: Int, previous: Rect?) {
        if (!gainFocus) {
            reset()
            hideIfActive()
        }
        super.onFocusChanged(gainFocus, direction, previous)
    }

    override fun onWindowFocusChanged(focused: Boolean) {
        if (!focused) reset()
        super.onWindowFocusChanged(focused)
    }

    fun dispose() {
        if (disposed) return
        disposed = true
        reset()
        hideIfActive()
        clearFocus()
    }

    override fun onDetachedFromWindow() {
        dispose()
        super.onDetachedFromWindow()
    }

    private inner class Connection : BaseInputConnection(this@StreamImeView, true) {
        private val input = StreamIme(submit)
        private fun current() = !disposed && connection === this && isAttachedToWindow && isFocused && hasWindowFocus()

        // Advertise only the active composition, never already committed text.
        fun sync() {
            val buffer = editable ?: return
            BaseInputConnection.removeComposingSpans(buffer)
            buffer.replace(0, buffer.length, " " + input.composing)
            val end = buffer.length
            if (end > 1) super.setComposingRegion(1, end)
            Selection.setSelection(buffer, end)
            manager?.updateSelection(this@StreamImeView, end, end, if (end > 1) 1 else -1, if (end > 1) end else -1)
        }

        override fun setComposingText(text: CharSequence?, newCursorPosition: Int): Boolean {
            if (!current()) return false
            input.compose(text?.toString().orEmpty())
            sync()
            return true
        }

        override fun finishComposingText(): Boolean {
            if (!current()) return false
            input.finish()
            sync()
            return true
        }

        override fun commitText(text: CharSequence?, newCursorPosition: Int): Boolean {
            if (!current()) return false
            val sent = input.commit(text?.toString().orEmpty())
            sync()
            return sent
        }

        // Some IMEs ask the focused editor to paste instead of committing text.
        // Read only an explicit text item, never resolve clipboard URIs.
        override fun performContextMenuAction(id: Int): Boolean {
            if (id != android.R.id.paste && id != android.R.id.pasteAsPlainText) return false
            if (!current()) return false
            val clip = try {
                context.getSystemService(ClipboardManager::class.java)?.primaryClip
            } catch (_: SecurityException) {
                null
            } ?: return false
            if (clip.itemCount == 0) return false
            val text = clip.getItemAt(0).text?.takeIf { it.isNotEmpty() } ?: return false
            return commitText(text, 1)
        }

        override fun deleteSurroundingText(beforeLength: Int, afterLength: Int) =
            erase(beforeLength, afterLength, false)

        override fun deleteSurroundingTextInCodePoints(beforeLength: Int, afterLength: Int) =
            erase(beforeLength, afterLength, true)

        private fun erase(before: Int, after: Int, codePoints: Boolean): Boolean {
            if (!current()) return false
            val sent = input.delete(before, after, codePoints)
            sync()
            return sent
        }

        override fun performEditorAction(actionCode: Int): Boolean =
            current() && actionCode in EditorInfo.IME_ACTION_UNSPECIFIED..EditorInfo.IME_ACTION_PREVIOUS &&
                input.action("\n")

        override fun sendKeyEvent(event: KeyEvent): Boolean {
            if (!current() || event.isCanceled || !event.hasNoModifiers()) return false
            if (event.action == KeyEvent.ACTION_UP) return true
            if (event.action != KeyEvent.ACTION_DOWN) return false
            return when (event.keyCode) {
                KeyEvent.KEYCODE_DEL -> erase(1, 0, true)
                KeyEvent.KEYCODE_ENTER, KeyEvent.KEYCODE_NUMPAD_ENTER -> input.action("\n")
                KeyEvent.KEYCODE_SPACE -> input.action(" ")
                else -> false
            }
        }

        override fun closeConnection() {
            if (connection === this) connection = null
            input.close()
            editable?.clear()
            super.closeConnection()
        }
    }
}
