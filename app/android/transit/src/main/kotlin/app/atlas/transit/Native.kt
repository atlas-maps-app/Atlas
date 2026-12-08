package app.atlas.transit

/**
 * The planner's JNI entry points (`jni/atlastransit.cpp`, which registers them when the library loads: a function
 * here that the library has otherwise fails the load, never a later call). Pure Kotlin, so the module's JVM tests
 * load the host build through this same class. An app goes through [Timetable], which holds what these owe each
 * other: a handle is a timetable that is open, and no call meets its close.
 */
internal object Native {
    /** Why [open] gave no timetable, where the reason is the glue's own (below 0; the library's are [Wire]'s). */
    const val NO_PATH = -1
    const val NO_FILE = -2
    const val NOT_MAPPED = -3
    const val NO_MEMORY = -4

    /** Why [plan] gave no answer, where the reason is the glue's own (the library's are [Wire.BUSY] and on). */
    const val NO_MEMORY_TO_PLAN = -100

    /** The library as the process has it; the tests' own are tried apart from it ([Library]). */
    val library = Library()

    /** The library's interface ([Wire.ABI], or the load is refused). */
    @JvmStatic external fun abi(): Int

    /**
     * Opens the timetable in the file at [path] (its bytes as the system has them, UTF-8 on Android), mapped in
     * native memory until [close]; its index held to [memoryMost] bytes (0: the library's own bound). The handle, or
     * 0 with the reason in `why[0]`.
     */
    @JvmStatic external fun open(path: ByteArray, memoryMost: Int, why: IntArray): Long

    /** Closes it, after every other call on it has returned. */
    @JvmStatic external fun close(handle: Long)

    @JvmStatic external fun number(handle: Long, what: Int, id: Int, at: Int): Int

    /** A name's bytes, UTF-8; null for no bytes. */
    @JvmStatic external fun text(handle: Long, what: Int, id: Int, at: Int): ByteArray?

    @JvmStatic external fun meta(handle: Long, key: ByteArray): ByteArray?

    /**
     * Plans and gives the answer's numbers, which are this call's own. Null where nothing was planned, with the
     * reason in `why[0]`: the library's ([Wire.UNREADABLE], [Wire.BUSY], [Wire.NO_TIMETABLE], [Wire.NO_ROOM]) or
     * [NO_MEMORY_TO_PLAN].
     */
    @JvmStatic external fun plan(handle: Long, query: IntArray, fromWalks: IntArray?, toWalks: IntArray?, wishes: IntArray?, why: IntArray): IntArray?

    /** Tells the plan under way to stop; from any thread. */
    @JvmStatic external fun stop(handle: Long)

    /** Gives the working memory back: 1, or why not ([Wire.BUSY] while a plan is under way, [Wire.NO_TIMETABLE]). */
    @JvmStatic external fun trim(handle: Long): Int
}

/**
 * Loading the library, once. Where it does not load, the app goes on without public transport: nothing here throws,
 * and [load] says why for whoever writes it down.
 */
internal class Library {
    /** null: not tried yet; "": loaded; otherwise why it did not load. */
    @Volatile
    private var state: String? = null

    /**
     * Loads libatlastransit.so from the APK, or the host build at [path] (the JVM tests), the first time; null when
     * it is loaded, else the reason, the same every time after: the library is missing, was built for another
     * [Native], or is of another interface than [Wire.ABI].
     */
    @Synchronized
    fun load(path: String? = null): String? {
        state?.let { return it.ifEmpty { null } }
        val outcome = try {
            if (path != null) System.load(path) else System.loadLibrary("atlastransit")
            val library = Native.abi()
            if (library != Wire.ABI) "the planner's library is of interface $library, the app's side of ${Wire.ABI}" else ""
        } catch (e: LinkageError) {
            "the planner's library did not load: ${e.message}"
        } catch (e: SecurityException) {
            "the planner's library may not be loaded: ${e.message}"
        }
        state = outcome
        return outcome.ifEmpty { null }
    }
}
