// SPDX-License-Identifier: GPL-3.0-or-later
package io.github.madhurmishra9.aiocad.viewport

import android.os.Handler
import android.os.Looper
import android.util.Log
import android.view.Surface
import io.flutter.embedding.engine.plugins.FlutterPlugin
import io.flutter.embedding.engine.plugins.activity.ActivityAware
import io.flutter.embedding.engine.plugins.activity.ActivityPluginBinding
import io.flutter.plugin.common.MethodCall
import io.flutter.plugin.common.MethodChannel
import io.flutter.view.TextureRegistry

/** JNI entry points implemented in src/main/cpp/aiocad_viewport_jni.cpp. */
internal object NativeBridge {
    init {
        // Load the engine first so its JNI_OnLoad hands the JavaVM to Filament.
        System.loadLibrary("aiocad_core")
        System.loadLibrary("aiocad_viewport_jni")
    }

    /** Returns an opaque instance handle (0 on failure; see lastError()). */
    external fun create(surface: Surface, width: Int, height: Int): Long
    external fun viewportPointer(handle: Long): Long
    external fun backend(handle: Long): Int
    external fun setSurface(handle: Long, surface: Surface?, width: Int, height: Int): Boolean
    external fun destroy(handle: Long)
    external fun lastError(): String

    private val mainThread = Handler(Looper.getMainLooper())

    /** Set by the plugin: called on the main thread after the engine presented a frame. */
    @Volatile
    var frameListener: ((Long) -> Unit)? = null

    /** Called from native code on the engine's render thread (see aiocad_viewport_jni.cpp). */
    @JvmStatic
    fun onFrame(handle: Long) {
        mainThread.post { frameListener?.invoke(handle) }
    }
}

private const val TAG = "AIO-CAD"

/**
 * Android glue for the AIO-CAD viewport (ADR-006): a Flutter SurfaceProducer provides the Surface,
 * the engine renders into it directly through a Filament swapchain (zero copy).
 */
class AiocadViewportPlugin : FlutterPlugin, MethodChannel.MethodCallHandler, ActivityAware {
    private lateinit var channel: MethodChannel
    private var openedFiles: OpenedFiles? = null
    private lateinit var textures: TextureRegistry
    private val instances = HashMap<Long, Instance>()

    private class Instance(val producer: TextureRegistry.SurfaceProducer) {
        var handle: Long = 0
        var width = 0
        var height = 0
    }

    override fun onAttachedToEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        textures = binding.textureRegistry
        channel = MethodChannel(binding.binaryMessenger, "io.github.madhurmishra9.aiocad/viewport")
        channel.setMethodCallHandler(this)
        openedFiles = OpenedFiles(binding.binaryMessenger)
        // The engine renders on demand: tell Flutter each time a new image is in the producer,
        // otherwise the Texture keeps showing nothing until something else triggers a Flutter frame.
        NativeBridge.frameListener = { handle -> instances[handle]?.producer?.scheduleFrame() }
    }

    override fun onDetachedFromEngine(binding: FlutterPlugin.FlutterPluginBinding) {
        channel.setMethodCallHandler(null)
        openedFiles?.dispose()
        openedFiles = null
        NativeBridge.frameListener = null
        for (inst in instances.values) release(inst)
        instances.clear()
    }

    // "Open with" intents reach the activity (OpenedFiles).
    override fun onAttachedToActivity(binding: ActivityPluginBinding) {
        openedFiles?.attach(binding)
    }

    override fun onDetachedFromActivityForConfigChanges() {
        openedFiles?.detach()
    }

    override fun onReattachedToActivityForConfigChanges(binding: ActivityPluginBinding) {
        openedFiles?.attach(binding)
    }

    override fun onDetachedFromActivity() {
        openedFiles?.detach()
    }

    override fun onMethodCall(call: MethodCall, result: MethodChannel.Result) {
        when (call.method) {
            "create" -> create(call, result)
            "resize" -> resize(call, result)
            "dispose" -> dispose(call, result)
            else -> result.notImplemented()
        }
    }

    private fun create(call: MethodCall, result: MethodChannel.Result) {
        val w = call.argument<Int>("width") ?: 0
        val h = call.argument<Int>("height") ?: 0
        if (w <= 0 || h <= 0 || w > 16384 || h > 16384) {
            result.error("bad_args", "width/height out of range", null); return
        }
        val producer = textures.createSurfaceProducer()
        producer.setSize(w, h)
        val inst = Instance(producer)
        inst.width = w
        inst.height = h
        inst.handle = NativeBridge.create(producer.surface, w, h)
        if (inst.handle == 0L) {
            val msg = NativeBridge.lastError()
            producer.release()
            result.error("engine", msg, null); return
        }
        Log.i(TAG, "viewport created: ${w}x$h, texture ${producer.id()}, backend ${NativeBridge.backend(inst.handle)}")
        producer.setCallback(object : TextureRegistry.SurfaceProducer.Callback {
            override fun onSurfaceAvailable() {
                Log.i(TAG, "surface available: ${inst.width}x${inst.height}")
                NativeBridge.setSurface(inst.handle, producer.surface, inst.width, inst.height)
            }

            override fun onSurfaceCleanup() {
                Log.i(TAG, "surface cleanup")
                NativeBridge.setSurface(inst.handle, null, 0, 0)
            }
        })
        instances[inst.handle] = inst
        result.success(
            mapOf(
                "textureId" to producer.id(),
                "handle" to inst.handle,
                "viewport" to NativeBridge.viewportPointer(inst.handle),
                "backend" to NativeBridge.backend(inst.handle),
            )
        )
    }

    private fun resize(call: MethodCall, result: MethodChannel.Result) {
        val inst = instances[call.argument<Number>("handle")?.toLong() ?: 0L]
        if (inst == null) { result.error("bad_args", "unknown handle", null); return }
        val w = call.argument<Int>("width") ?: 0
        val h = call.argument<Int>("height") ?: 0
        if (w <= 0 || h <= 0) { result.error("bad_args", "bad size", null); return }
        inst.width = w
        inst.height = h
        Log.i(TAG, "resize: ${w}x$h")
        inst.producer.setSize(w, h)
        if (!NativeBridge.setSurface(inst.handle, inst.producer.surface, w, h)) {
            result.error("engine", NativeBridge.lastError(), null); return
        }
        result.success(null)
    }

    private fun dispose(call: MethodCall, result: MethodChannel.Result) {
        val inst = instances.remove(call.argument<Number>("handle")?.toLong() ?: 0L)
        if (inst == null) { result.error("bad_args", "unknown handle", null); return }
        release(inst)
        result.success(null)
    }

    private fun release(inst: Instance) {
        NativeBridge.destroy(inst.handle)
        inst.producer.release()
    }
}
