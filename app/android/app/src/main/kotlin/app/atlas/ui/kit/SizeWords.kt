package app.atlas.ui.kit

import android.content.res.Resources
import androidx.compose.runtime.Composable
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.ui.platform.LocalContext
import app.atlas.R
import java.util.Locale
import kotlin.math.ceil

/**
 * A size in words, in the user's language (the loading states, 1 Dec 2026, K5): "640 MB", "1.9 GB", "1,9 Go" in French,
 * and "at least 640 MB" where the size is a guess (a map built on the phone, an import, routing tiles of unknown size).
 * One way for every screen that says a size, so that a guess reads the same on Mine's card, its estimate (which writes
 * such a sum "≥" today) and a download's button.
 */
object SizeWords {
    /** The unit a size is said in, and its number as written in [locale]: whole bytes, kB rounded up, MB rounded, GB to a tenth. */
    fun parts(bytes: Long, locale: Locale): Pair<Int, String> {
        val b = bytes.coerceAtLeast(0L)
        return when {
            b < 1_000L -> R.string.kit_size_b to b.toString()
            b < 1_000_000L -> R.string.kit_size_kb to ceil(b / 1_000.0).toLong().toString()
            // 999.6 MB would round to "1000 MB": said as 1.0 GB
            b < 999_500_000L -> R.string.kit_size_mb to Math.round(b / 1e6).toString()
            else -> R.string.kit_size_gb to String.format(locale, "%.1f", b / 1e9)
        }
    }

    /** [bytes] in words; with [guess], "at least" before it. */
    fun of(res: Resources, bytes: Long, guess: Boolean = false): String {
        val locale = res.configuration.locales[0] ?: Locale.getDefault()
        val (unit, number) = parts(bytes, locale)
        val size = res.getString(unit, number)
        return if (guess) res.getString(R.string.kit_size_at_least, size) else size
    }
}

/** [bytes] in words as [SizeWords.of] says them, in the screen's language; with [guess], "at least" before it. */
@Composable
fun sizeWords(bytes: Long, guess: Boolean = false): String {
    LocalConfiguration.current
    return SizeWords.of(LocalContext.current.resources, bytes, guess)
}
