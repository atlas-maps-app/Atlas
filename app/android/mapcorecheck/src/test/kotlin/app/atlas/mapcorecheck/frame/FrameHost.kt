package app.atlas.mapcorecheck.frame

import java.io.File
import java.nio.ByteBuffer

/**
 * The frame core's entry points in the core's host build (`CP/jni/TestFrame.cpp`, plan-vector K7), loaded from
 * `-Datlas.mapcore.host`.
 */
internal object FrameHost {
    /** The layout version of these entry points; a library of another is refused. */
    const val ABI = 2

    init {
        val path = System.getProperty("atlas.mapcore.host") ?: error("atlas.mapcore.host names no host build of the core")
        require(File(path).isFile) { "no host build of the core at $path" }
        System.load(path)
        check(abi() == ABI) { "the host build's frame entry points are version ${abi()}, these tests' $ABI" }
    }

    @JvmStatic external fun abi(): Int

    /**
     * The frame's counts over render packs (`id=path`) at a camera state and a theme block: `pass`, `kind` and `total`
     * lines, then `fse opaque <x> translucent <x>` from the overdraw mode; null on a failure.
     */
    @JvmStatic external fun stats(packs: Array<String>, active: String?, camera: ByteBuffer, theme: ByteBuffer, full: Boolean): String?

    /** Why the last frame drawn on this thread failed, and what it noted. */
    @JvmStatic external fun lastError(): String

    @JvmStatic external fun lastNotes(): String
}
