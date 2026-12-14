package com.goldsrcreborn.app.audio

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import com.goldsrcreborn.app.data.NativeEngineBridge

class VoiceCaptureManager(
    private val context: Context,
    private val engine: NativeEngineBridge
) {
    @Volatile
    private var running = false

    @Volatile
    private var activeAudioRecord: AudioRecord? = null

    private var captureThread: Thread? = null

    fun hasRecordPermission(): Boolean {
        return context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) ==
            PackageManager.PERMISSION_GRANTED
    }

    fun start(): Boolean {
        if (running) return true
        if (captureThread != null) {
            stop()
        }
        if (!hasRecordPermission()) {
            return false
        }
        val rawMinBuf = AudioRecord.getMinBufferSize(
            SAMPLE_RATE,
            AudioFormat.CHANNEL_IN_MONO,
            AudioFormat.ENCODING_PCM_16BIT
        )
        if (rawMinBuf <= 0) return false
        val minBuf = rawMinBuf.coerceAtLeast(1280)
        val rec = try {
            AudioRecord(
                MediaRecorder.AudioSource.VOICE_COMMUNICATION,
                SAMPLE_RATE,
                AudioFormat.CHANNEL_IN_MONO,
                AudioFormat.ENCODING_PCM_16BIT,
                minBuf
            )
        } catch (_: SecurityException) {
            null
        } ?: return false

        if (rec.state != AudioRecord.STATE_INITIALIZED) {
            rec.release()
            return false
        }

        activeAudioRecord = rec
        running = true
        captureThread = Thread({
            val chunk = ShortArray(320)
            try {
                rec.startRecording()
                while (running) {
                    val read = rec.read(chunk, 0, chunk.size)
                    if (read > 0 && engine.isSurfaceReady) {
                        engine.pushVoicePcm(if (read == chunk.size) chunk else chunk.copyOf(read))
                    }
                }
            } catch (_: Exception) {
            } finally {
                if (activeAudioRecord === rec) {
                    activeAudioRecord = null
                }
                try {
                    rec.stop()
                } catch (_: Exception) {
                }
                rec.release()
            }
        }, "GoldSrcVoicePtt").apply {
            isDaemon = true
            start()
        }
        return true
    }

    fun stop() {
        running = false
        val rec = activeAudioRecord
        activeAudioRecord = null
        if (rec != null) {
            try {
                rec.stop()
            } catch (_: Exception) {
            }
        }
        val t = captureThread
        captureThread = null
        if (t != null && t !== Thread.currentThread()) {
            try {
                t.join(250L)
            } catch (_: InterruptedException) {
            }
        }
    }

    companion object {
        private const val SAMPLE_RATE = 16000
    }
}
