package com.charactertwin.sheep

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.Color
import android.graphics.Paint
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.HapticFeedbackConstants
import android.view.MotionEvent
import android.view.VelocityTracker
import android.view.View
import android.widget.Button
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.random.Random

/**
 * Cake mode (its own screen, no conversation needed): the grass cake (models/dangao.glb, as pictures of it
 * turning: res/drawable-nodpi/cake_sheet.webp from scripts/cake_sprites.py) on a black screen. It slides
 * when you tilt the phone, turning as it goes. Tilt the top of the phone down and it slides up and off the
 * top edge: gone (onGive -> link "cake"), and the sheep's cake scene starts with it falling from his sky.
 * A finger can push or flick it too. Sides and bottom are walls; the top is always open.
 *
 * Tilt = the gravity sensor (Android fuses gyroscope + accelerometer); the accelerometer, smoothed, if not.
 */
class CakeMode(
    ctx: Context,
    private val canGive: () -> Boolean,
    private val onGive: () -> Unit,
    private val onClose: () -> Unit,
) : FrameLayout(ctx), SensorEventListener {

    companion object {
        private const val HINT = "Tilt the phone forward ↑ to slide the cake to him"
        private const val OFFLINE = "The sheep is offline, the cake did not reach him: press 开始 on the board"
        private const val SENT = "Whoosh! Look at Lan Yangyang 👀"
        private const val NEW_CAKE_MS = 2200L
        private const val FRAMES = 24                // cake_sheet.webp: FRAMES pictures, COLS a row
        private const val COLS = 6
    }

    private val d = resources.displayMetrics.density
    private val sensors = ctx.getSystemService(Context.SENSOR_SERVICE) as SensorManager
    private val gravity = sensors.getDefaultSensor(Sensor.TYPE_GRAVITY)
    private val accel = sensors.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)
    private var gx = 0f                              // "up" as the sensor reports it (m/s²): x right, y top
    private var gy = 9.8f
    private var listening = false

    private val table = Table(ctx)
    private val hint = TextView(ctx).apply {
        text = HINT; textSize = 16f; gravity = Gravity.CENTER
        setTextColor(Color.parseColor("#B8B8B8"))
    }

    init {
        setBackgroundColor(Color.BLACK)
        isClickable = true                           // nothing under it gets the touches
        addView(table, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT))
        val bar = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            setPadding((16 * d).toInt(), 0, (16 * d).toInt(), (20 * d).toInt())
        }
        bar.addView(hint, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT))
        bar.addView(Button(ctx).apply {
            text = "✕  Back to the chat"; textSize = 16f; isAllCaps = false
            setTextColor(Color.WHITE)
            background = GradientDrawable().apply { setColor(Color.parseColor("#262626")); cornerRadius = 30 * d }
            setOnClickListener { onClose() }
        }, LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, (56 * d).toInt()).apply { topMargin = (10 * d).toInt() })
        addView(bar, LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT, Gravity.BOTTOM))
        visibility = GONE
    }

    fun open() {
        visibility = VISIBLE
        keepScreenOn = true
        hint.text = HINT
        table.newCake()
        resume()
    }

    fun close() {
        pause()
        keepScreenOn = false
        visibility = GONE
    }

    val isOpen get() = visibility == VISIBLE

    fun resume() {
        if (!isOpen || listening) return
        val s = gravity ?: accel ?: return
        sensors.registerListener(this, s, SensorManager.SENSOR_DELAY_GAME)
        listening = true
        table.lastNs = 0
        table.postInvalidateOnAnimation()
    }

    fun pause() {
        if (listening) sensors.unregisterListener(this)
        listening = false
    }

    override fun onSensorChanged(e: SensorEvent) {
        if (e.sensor.type == Sensor.TYPE_GRAVITY) { gx = e.values[0]; gy = e.values[1] }
        else { gx += (e.values[0] - gx) * 0.2f; gy += (e.values[1] - gy) * 0.2f }   // smooth out shakes
    }

    override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) {}

    private class Spark(var x: Float, var y: Float, val ch: String, val size: Float) { var age = 0f }

    /** The top edge (where he is), the turning cake, the sparkles; the sliding runs in onDraw. */
    private inner class Table(ctx: Context) : View(ctx) {
        var lastNs = 0L
        private var x = 0f; private var y = 0f      // the cake's middle (px)
        private var vx = 0f; private var vy = 0f    // px/s
        private var lean = 0f
        private var spin = 0f                        // how far it has turned (radians): picks the picture
        private var shown = 0f                       // 0..1: a new cake pops in
        private var gone = false                     // in the sky, a new one comes soon
        private var sent = false                     // past the top edge: sent to the sheep, it flies on out
        private var dragging = false
        private var vt: VelocityTracker? = null
        private val sparks = ArrayList<Spark>()
        private var sparkT = 0f

        private val r get() = 64 * d                 // the cake's radius
        private val floor get() = height - 150 * d   // above the hint and the button

        private val emoji = Paint(Paint.ANTI_ALIAS_FLAG).apply { textAlign = Paint.Align.CENTER }
        private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            textAlign = Paint.Align.CENTER; color = Color.parseColor("#707070")
        }
        private val pic = Paint(Paint.FILTER_BITMAP_FLAG)
        private val sheet: Bitmap = BitmapFactory.decodeResource(resources, R.drawable.cake_sheet,
            BitmapFactory.Options().apply { inScaled = false })
        private val fw = sheet.width / COLS
        private val src = Rect()
        private val dst = RectF()

        fun newCake() {
            x = width / 2f; y = if (height > 0) height * 0.62f else 0f
            vx = 0f; vy = 0f; lean = 0f
            gone = false; sent = false; shown = 0f
        }

        override fun onSizeChanged(w: Int, h: Int, ow: Int, oh: Int) {
            if (!gone) { x = w / 2f; y = h * 0.62f }
        }

        override fun onTouchEvent(e: MotionEvent): Boolean {
            when (e.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    if (gone || sent || hypot(e.x - x, e.y - y) > r * 1.6f) return false
                    dragging = true
                    vt = VelocityTracker.obtain().also { it.addMovement(e) }
                }
                MotionEvent.ACTION_MOVE -> if (dragging) {
                    vt?.addMovement(e)
                    x = e.x.coerceIn(r, width - r); y = min(e.y, floor - r)
                }
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> if (dragging) {
                    vt?.let { it.addMovement(e); it.computeCurrentVelocity(1000); vx = it.xVelocity; vy = it.yVelocity; it.recycle() }
                    val top = 4000 * d
                    vx = vx.coerceIn(-top, top); vy = vy.coerceIn(-top, top)
                    vt = null; dragging = false
                }
            }
            return true
        }

        private fun step(dt: Float) {
            if (gone) return
            shown = min(1f, shown + dt / 0.35f)
            if (sent) {                              // on its way: straight out, no more tilt or walls
                vy = min(vy, -900 * d)
                x += vx * dt; y += vy * dt
                if (y < -r * 1.4f) gone = true
            } else if (!dragging) {
                // the tilt pulls it toward the lower side: full gravity crosses the screen in ~1.2 s
                val k = height / 9.8f * 1.4f
                if (hypot(vx, vy) < 25 * d && hypot(gx, gy) < 0.9f) { vx = 0f; vy = 0f }   // flat: it stays
                else {
                    vx += -gx * k * dt; vy += gy * k * dt
                    val f = max(0f, 1f - 0.9f * dt)  // a little friction on the tray
                    vx *= f; vy *= f
                }
                x += vx * dt; y += vy * dt
                if (x < r) { x = r; vx = -vx * 0.4f }
                if (x > width - r) { x = width - r; vx = -vx * 0.4f }
                if (y > floor - r) { y = floor - r; vy = -vy * 0.35f }
                if (y < 0 && vy < 0) toTheSky()      // its middle past the top: sent now (the board's cake shows soon)
            }
            spin += vx * dt / r * 0.6f + vy * dt / r * 0.15f   // it turns as it slides
            lean += ((vx / (40 * d)).coerceIn(-20f, 20f) - lean) * min(1f, dt * 10f)
            // a sparkle trail when it goes fast
            sparkT += dt
            if (hypot(vx, vy) > 700 * d && sparkT > 0.04f) {
                sparkT = 0f
                sparks.add(Spark(x + (Random.nextFloat() - 0.5f) * r, y + r * 0.5f + (Random.nextFloat() - 0.5f) * r * 0.5f,
                    if (Random.nextInt(3) == 0) "⭐" else "✨", (14 + Random.nextInt(8)) * d))
            }
        }

        private fun toTheSky() {
            sent = true
            performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY)
            if (canGive()) { onGive(); hint.text = SENT } else hint.text = OFFLINE
            postDelayed({ if (isOpen) { hint.text = HINT; newCake() } }, NEW_CAKE_MS)
        }

        override fun onDraw(c: Canvas) {
            val now = System.nanoTime()
            val dt = if (lastNs == 0L) 0f else min(0.05f, (now - lastNs) / 1e9f)
            lastNs = now
            step(dt)

            // where he is: the top edge
            text.textSize = 16 * d
            c.drawText(if (canGive()) "↑   Lan Yangyang   ↑" else "↑   the sheep is offline   ↑", width / 2f, 40 * d, text)

            // sparkles
            val it = sparks.iterator()
            while (it.hasNext()) {
                val s = it.next()
                s.age += dt; s.y += 30 * d * dt
                if (s.age > 0.55f) { it.remove(); continue }
                emoji.textSize = s.size * (1f - s.age)
                emoji.alpha = (255 * (1f - s.age / 0.55f)).toInt()
                c.drawText(s.ch, s.x, s.y, emoji)
            }
            emoji.alpha = 255

            if (!gone) {
                val pop = if (shown < 1f) overshoot(shown) else 1f
                val turns = spin / (2 * Math.PI.toFloat())
                val k = Math.floorMod((turns * FRAMES).toInt(), FRAMES)
                src.set((k % COLS) * fw, (k / COLS) * fw, (k % COLS + 1) * fw, (k / COLS + 1) * fw)
                val half = r * 1.25f
                c.save()
                c.translate(x, y)
                c.rotate(lean * 0.5f)
                c.scale(pop, pop)
                dst.set(-half, -half, half, half)
                c.drawBitmap(sheet, src, dst, pic)
                c.restore()
            }
            if (listening) postInvalidateOnAnimation()
        }

        private fun overshoot(t: Float): Float { val s = 2f; val u = t - 1f; return u * u * ((s + 1) * u + s) + 1f }
    }
}
