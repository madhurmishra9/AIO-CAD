// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.madhurmishra9.aiocad.viewport

import android.app.Activity
import android.content.Intent
import android.net.Uri
import android.os.Handler
import android.os.Looper
import android.provider.OpenableColumns
import android.util.Log
import io.flutter.embedding.engine.plugins.activity.ActivityPluginBinding
import io.flutter.plugin.common.BinaryMessenger
import io.flutter.plugin.common.MethodChannel
import io.flutter.plugin.common.PluginRegistry
import java.io.File
import java.util.UUID
import java.util.concurrent.Executors

private const val TAG = "AIO-CAD"
private const val HANDLED = "io.github.madhurmishra9.aiocad.handled"
private const val MAX_BYTES = 1L shl 30 // the core refuses larger files anyway

/**
 * Files another app asks AIO-CAD to open ("Open with" on a .aiocad, .dxf, .dwg or 3D file). Each is copied
 * into the app's cache, as Import… does (KNOWN_GAPS G20); Dart takes the copies through the
 * `opened_files` channel and deletes them once read.
 */
internal class OpenedFiles(messenger: BinaryMessenger) : PluginRegistry.NewIntentListener {
    private val channel = MethodChannel(messenger, "io.github.madhurmishra9.aiocad/opened_files")
    private val mainThread = Handler(Looper.getMainLooper())
    private val copier = Executors.newSingleThreadExecutor()
    private val pending = ArrayList<Map<String, Any>>() // main thread only
    private var binding: ActivityPluginBinding? = null

    init {
        channel.setMethodCallHandler { call, result ->
            if (call.method == "take") {
                result.success(ArrayList(pending))
                pending.clear()
            } else {
                result.notImplemented()
            }
        }
    }

    fun attach(b: ActivityPluginBinding) {
        binding = b
        b.addOnNewIntentListener(this)
        handle(b.activity, b.activity.intent)
    }

    fun detach() {
        binding?.removeOnNewIntentListener(this)
        binding = null
    }

    fun dispose() {
        detach()
        channel.setMethodCallHandler(null)
        copier.shutdown()
    }

    override fun onNewIntent(intent: Intent): Boolean {
        val activity = binding?.activity ?: return false
        return handle(activity, intent)
    }

    private fun handle(activity: Activity, intent: Intent?): Boolean {
        if (intent == null || intent.action != Intent.ACTION_VIEW) return false
        // Reopening from Recents, or recreating the activity, delivers the same intent again.
        if (intent.getBooleanExtra(HANDLED, false)) return false
        if (intent.flags and Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY != 0) return false
        val uri = intent.data ?: return false
        intent.putExtra(HANDLED, true)
        val resolver = activity.contentResolver
        val cache = File(activity.cacheDir, "opened")
        val mime = intent.type ?: resolver.getType(uri)
        copier.execute {
            try {
                val name = displayName(activity, uri)
                val dir = File(cache, UUID.randomUUID().toString())
                if (!dir.mkdirs()) throw java.io.IOException("can't create $dir")
                var out = File(dir, name)
                resolver.openInputStream(uri).use { input ->
                    if (input == null) throw java.io.IOException("no data")
                    out.outputStream().use { output ->
                        val buf = ByteArray(1 shl 16)
                        var total = 0L
                        while (true) {
                            val n = input.read(buf)
                            if (n < 0) break
                            total += n
                            if (total > MAX_BYTES) throw java.io.IOException("file is larger than 1 GB")
                            output.write(buf, 0, n)
                        }
                    }
                }
                // A name without a known extension (some apps share "document" or a number):
                // a zip is an AIO-CAD file, one starting "AC1" or "MC0" a DWG file, 3D files go by
                // the type they were sent with, and anything else is treated as DXF.
                if (!hasKnownExtension(name)) {
                    val head = ByteArray(3)
                    val n = out.inputStream().use { it.read(head) }
                    val magic = if (n == 3) String(head, Charsets.ISO_8859_1) else ""
                    val ext = when {
                        magic.startsWith("PK") -> ".aiocad"
                        magic == "AC1" || magic == "MC0" -> ".dwg"
                        magic == "ISO" -> ".step"
                        mime == null -> ".dxf"
                        mime.endsWith("iges") -> ".iges"
                        mime.contains("stl") || mime.endsWith("sla") -> ".stl"
                        mime == "model/obj" || mime.endsWith("tgif") -> ".obj"
                        else -> ".dxf"
                    }
                    val renamed = File(dir, name + ext)
                    if (out.renameTo(renamed)) out = renamed
                }
                val entry = mapOf<String, Any>("path" to out.absolutePath, "name" to out.name, "copy" to true)
                mainThread.post {
                    pending.add(entry)
                    channel.invokeMethod("available", null)
                }
            } catch (e: Exception) {
                Log.w(TAG, "can't open $uri ($mime): $e")
                mainThread.post {
                    pending.add(mapOf("name" to displayNameOrUri(uri), "error" to (e.message ?: e.toString())))
                    channel.invokeMethod("available", null)
                }
            }
        }
        return true
    }

    private fun displayName(activity: Activity, uri: Uri): String {
        var name: String? = null
        if (uri.scheme == "content") {
            try {
                activity.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { c ->
                    if (c.moveToFirst() && !c.isNull(0)) name = c.getString(0)
                }
            } catch (e: Exception) {
                Log.w(TAG, "no display name for $uri: $e")
            }
        }
        return sanitise(name ?: displayNameOrUri(uri))
    }

    private fun displayNameOrUri(uri: Uri) = uri.lastPathSegment?.substringAfterLast('/') ?: "document"

    private fun sanitise(name: String): String {
        val clean = name.replace(Regex("[/\\\\:*?\"<>|\\u0000-\\u001f]"), "_").trim().trimStart('.')
        return clean.ifEmpty { "document" }.take(120)
    }

    private fun hasKnownExtension(name: String): Boolean {
        val known = setOf("aiocad", "dxf", "dwg", "step", "stp", "iges", "igs", "stl", "obj")
        return name.substringAfterLast('.', "").lowercase() in known
    }
}
