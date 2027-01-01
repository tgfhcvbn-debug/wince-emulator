package com.winceemu

import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Typeface
import android.widget.Toast
import android.net.Uri
import android.os.Bundle
import android.provider.OpenableColumns
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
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
    private lateinit var logScroll: ScrollView

    private fun queryName(uri: Uri): String {
        contentResolver.query(uri, null, null, null, null)?.use { c ->
            val idx = c.getColumnIndex(OpenableColumns.DISPLAY_NAME)
            if (idx >= 0 && c.moveToFirst()) return c.getString(idx)
        }
        return "module.bin"
    }

    private fun appendLog(msg: String) {
        logView.text = msg
        logScroll.post { logScroll.fullScroll(ScrollView.FOCUS_DOWN) }
    }

    private val pickDll = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        uri ?: return@registerForActivityResult
        try {
            val bytes = contentResolver.openInputStream(uri)?.use { it.readBytes() }
                ?: run { appendLog("DLL 열기 실패: 스트림 없음"); return@registerForActivityResult }
            appendLog(nativeLoadModule(queryName(uri), bytes, false))
        } catch (e: Exception) {
            appendLog("DLL 오류: ${e.message}")
        }
    }

    private val pickExe = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
        uri ?: return@registerForActivityResult
        try {
            val bytes = contentResolver.openInputStream(uri)?.use { it.readBytes() }
                ?: run { appendLog("EXE 열기 실패: 스트림 없음"); return@registerForActivityResult }
            appendLog(nativeLoadModule(queryName(uri), bytes, true))
        } catch (e: Exception) {
            appendLog("EXE 오류: ${e.message}")
        }
    }

    private fun tryAutoLoadFromSeFolder() {
        try {
            val seDir = File(getExternalFilesDir(null), "SE")
            val dll = File(seDir, "mfcce400.dll")
            val exe = File(seDir, "iNavi.exe")
            if (dll.exists() && exe.exists()) {
                val s1 = nativeLoadModule("mfcce400.dll", dll.readBytes(), false)
                val s2 = nativeLoadModule("iNavi.exe", exe.readBytes(), true)
                appendLog("자동 로드 성공\n$s1\n$s2")
            }
        } catch (e: Exception) {
            appendLog("자동 로드 오류: ${e.message}")
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val seDir = File(getExternalFilesDir(null), "SE").apply { mkdirs() }
        nativeInit(480, 272, seDir.absolutePath)

        logView = TextView(this).apply {
            text = "v1.0 부팅 준비 완료\n순서: DLL 추가(mfcce400.dll) → EXE 열기(iNavi.exe) → 부팅 실행"
            setPadding(20, 12, 20, 12)
            textSize = 11f
            typeface = Typeface.MONOSPACE
            setTextColor(Color.WHITE)
            setBackgroundColor(Color.parseColor("#111827"))
        }
        logScroll = ScrollView(this).apply {
            addView(logView)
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
            text = "실행 (500k)"
            setOnClickListener {
                nativeRunSteps(500000)
                appendLog(nativeGetStatus())
            }
        }
        val btnCopy = Button(this).apply {
            text = "로그 복사"
            setOnClickListener {
                val cm = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                cm.setPrimaryClip(ClipData.newPlainText("iNaviEmuLog", logView.text))
                Toast.makeText(this@MainActivity, "로그 복사됨", Toast.LENGTH_SHORT).show()
            }
        }

        val surface = SurfaceView(this).apply { holder.addCallback(this@MainActivity) }

        setContentView(LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(LinearLayout(this@MainActivity).apply {
                orientation = LinearLayout.HORIZONTAL
                addView(btnDll)
                addView(btnExe)
                addView(btnRun)
                addView(btnCopy)
            })
            addView(logScroll, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1.1f))
            addView(surface, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 0.9f))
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
