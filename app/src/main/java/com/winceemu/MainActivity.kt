package com.winceemu

import android.graphics.Bitmap
import android.graphics.Canvas
import android.net.Uri
import android.os.Bundle
import android.provider.OpenableColumns
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.widget.Button
import android.widget.LinearLayout
import android.widget.TextView
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import java.io.File
import java.util.concurrent.atomic.AtomicBoolean

class MainActivity : AppCompatActivity(), SurfaceHolder.Callback {

    companion object {
        init { System.loadLibrary("winceemu") }
    }

    private external fun nativeInit(width: Int, height: Int, storageRoot: String): Boolean
    private external fun nativeLoadModule(name: String, bytes: ByteArray, isMainExe: Boolean): String
    private external fun nativeRunSteps(maxSteps: Int): Int
    private external fun nativeRenderFramebuffer(bitmap: Bitmap)
    private external fun nativeGetStatus(): String

    private val running = AtomicBoolean(false)
    private var renderThread: Thread? = null
    private val framebuffer: Bitmap = Bitmap.createBitmap(480, 272, Bitmap.Config.ARGB_8888)
    private lateinit var logView: TextView

    private fun queryName(uri: Uri): String {
        contentResolver.query(uri, null, null, null, null)?.use { c ->
            val idx = c.getColumnIndex(OpenableColumns.DISPLAY_NAME)
            if (idx >= 0 && c.moveToFirst()) return c.getString(idx)
        }
        return "module.bin"
    }

    private val pickDll = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        uri ?: return@registerForActivityResult
        val bytes = contentResolver.openInputStream(uri)?.use { it.readBytes() } ?: return@registerForActivityResult
        logView.text = nativeLoadModule(queryName(uri), bytes, false)
    }

    private val pickExe = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        uri ?: return@registerForActivityResult
        val bytes = contentResolver.openInputStream(uri)?.use { it.readBytes() } ?: return@registerForActivityResult
        logView.text = nativeLoadModule(queryName(uri), bytes, true)
    }

    private fun tryAutoLoadFromSeFolder() {
        val seDir = File(getExternalFilesDir(null), "SE")
        val dll = File(seDir, "mfcce400.dll")
        val exe = File(seDir, "iNavi.exe")
        if (dll.exists() && exe.exists()) {
            val s1 = nativeLoadModule("mfcce400.dll", dll.readBytes(), false)
            val s2 = nativeLoadModule("iNavi.exe", exe.readBytes(), true)
            logView.text = "자동 로드 성공\n$s1\n$s2"
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val seDir = File(getExternalFilesDir(null), "SE").apply { mkdirs() }
        nativeInit(480, 272, seDir.absolutePath)

        logView = TextView(this).apply {
            text = "SE 폴더(${seDir.absolutePath})에 mfcce400.dll/iNavi.exe를 두면 자동 로드됩니다."
            setPadding(24, 16, 24, 16)
        }

        tryAutoLoadFromSeFolder()

        val btnDll = Button(this).apply {
            text = "DLL 추가"
            setOnClickListener { pickDll.launch(arrayOf("*/*")) }
        }
        val btnExe = Button(this).apply {
            text = "EXE 열기"
            setOnClickListener { pickExe.launch(arrayOf("*/*")) }
        }
        val btnRun = Button(this).apply {
            text = "2000스텝 실행"
            setOnClickListener {
                nativeRunSteps(2000)
                logView.text = nativeGetStatus()
            }
        }

        val surface = SurfaceView(this).apply { holder.addCallback(this@MainActivity) }

        setContentView(LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(logView)
            addView(LinearLayout(this@MainActivity).apply {
                orientation = LinearLayout.HORIZONTAL
                addView(btnDll)
                addView(btnExe)
                addView(btnRun)
            })
            addView(surface, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f))
        })
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        running.set(true)
        renderThread = Thread {
            while (running.get()) {
                nativeRenderFramebuffer(framebuffer)
                val canvas: Canvas? = holder.lockCanvas()
                if (canvas != null) {
                    try {
                        canvas.drawBitmap(framebuffer, null, android.graphics.Rect(0, 0, canvas.width, canvas.height), null)
                    } finally {
                        holder.unlockCanvasAndPost(canvas)
                    }
                }
                Thread.sleep(33)
            }
        }.also { it.start() }
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {}
    override fun surfaceDestroyed(holder: SurfaceHolder) {
        running.set(false)
        renderThread?.join(500)
    }
}
