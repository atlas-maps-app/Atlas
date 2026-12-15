package app.atlas.search

/**
 * A height above the sea, read in one place (Search's G5): the rule the peaks' board reads `ele` by, moved here word
 * for word from the app's `Peaks.parseEle`, which now calls it; a row's height reads it too. Over -500 m and under
 * 9000 m, so "NaN", "Infinity", "1e20" and "99999" are none, as is "4000 ft".
 */
object Elevation {
    /** The height in a tag: "2052", "1,234.5", "712 m", "2.052 m;2050"; null when it is not one number. */
    fun metres(text: String?): Double? {
        val t = text?.trim()?.substringBefore(';')?.removeSuffix("m")?.removeSuffix("M")?.trim() ?: return null
        if (t.isEmpty()) return null
        // "1,234.5" is a thousands comma; "1234,5" a decimal one.
        val normal = if (',' in t && '.' in t) t.replace(",", "") else if (Regex("""^\d+,\d{1,2}$""").matches(t)) t.replace(',', '.') else t.replace(",", "")
        return normal.toDoubleOrNull()?.takeIf { it > -500 && it < 9000 }
    }
}
