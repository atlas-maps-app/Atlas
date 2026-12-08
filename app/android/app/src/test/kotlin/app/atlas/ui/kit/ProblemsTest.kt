package app.atlas.ui.kit

import android.system.ErrnoException
import android.system.OsConstants
import app.atlas.providers.HttpException
import app.atlas.providers.NeedsKeyException
import app.atlas.providers.OsmRefusedException
import app.atlas.providers.OsmSignedOutException
import app.atlas.providers.SwitchedOffException
import app.atlas.tiles.HttpStatusException
import app.atlas.tiles.PackDownloader
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.FileNotFoundException
import java.io.IOException
import java.net.ConnectException
import java.net.NoRouteToHostException
import java.net.SocketException
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import java.nio.file.NoSuchFileException

/** K2: a failure's kind from the exception's type and fields, a test a kind, and its words in the four languages. */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class ProblemsTest {
    /** Each kind from its exception, and from the same exception wrapped (a region's error keeps its cause). */
    private fun assertKind(kind: Problem, t: Throwable) {
        assertEquals("$t", kind, Problem.of(t))
        assertEquals("$t wrapped", kind, Problem.of(IOException("could not get the region", t)))
    }

    /** A message that names another kind changes nothing: the kind comes from the type. */
    private val misleading = "HTTP 503 offline: No space left on device, timeout"

    @Test fun switchedOff() = assertKind(Problem.SWITCHED_OFF, SwitchedOffException("wikipedia", "en.wikipedia.org"))
    @Test fun needsAKey() = assertKind(Problem.NEEDS_KEY, NeedsKeyException("ocm"))
    @Test fun signedOut() = assertKind(Problem.SIGNED_OUT, OsmSignedOutException())
    @Test fun aDamagedDownload() = assertKind(Problem.DAMAGED, PackDownloader.ChecksumException(misleading))

    @Test
    fun noSpace() {
        assertKind(Problem.NO_SPACE, NoSpaceException(2_000_000_000, 1_000))
        // the system's own: an IOException whose cause is ENOSPC, as Android's file streams throw it
        assertKind(Problem.NO_SPACE, IOException("write failed", ErrnoException("write", OsConstants.ENOSPC)))
    }

    @Test
    fun offline() {
        assertKind(Problem.OFFLINE, OfflineException())
        assertKind(Problem.OFFLINE, UnknownHostException("overpass-api.de"))
        assertKind(Problem.OFFLINE, ConnectException("failed to connect"))
        // Android's own for EHOSTUNREACH and EADDRNOTAVAIL, a SocketException that would otherwise be NO_ANSWER
        assertKind(Problem.OFFLINE, NoRouteToHostException("Host unreachable"))
        // a bare IOException saying "offline" is not known by its words
        assertKind(Problem.OTHER, IOException("offline"))
    }

    @Test
    fun noAnswer() {
        assertKind(Problem.NO_ANSWER, SocketTimeoutException("timeout"))
        assertKind(Problem.NO_ANSWER, SocketException("Connection reset"))
    }

    /**
     * A connection's failure read by its cause, as Android's IoBridge gives it (an ErrnoException), also under OkHttp's
     * own ConnectException: refused is the server not answering, an unreachable network or host is no connection, and
     * without a cause it is no connection, as before.
     */
    @Test
    fun aConnectionThatFailedIsReadByItsCause() {
        fun connect(errno: Int) = ConnectException("failed to connect to overpass-api.de/1.2.3.4 (port 443)").apply { initCause(ErrnoException("isConnected", errno)) }
        fun okhttp(inner: Throwable) = ConnectException("Failed to connect to overpass-api.de/1.2.3.4:443").apply { initCause(inner) }
        assertKind(Problem.NO_ANSWER, connect(OsConstants.ECONNREFUSED))
        assertKind(Problem.NO_ANSWER, okhttp(connect(OsConstants.ECONNREFUSED)))
        assertKind(Problem.NO_ANSWER, connect(OsConstants.ETIMEDOUT))
        assertKind(Problem.OFFLINE, connect(OsConstants.ENETUNREACH))
        assertKind(Problem.OFFLINE, okhttp(connect(OsConstants.ENETUNREACH)))
        assertKind(Problem.OFFLINE, connect(OsConstants.EHOSTUNREACH))
        assertKind(Problem.OFFLINE, connect(OsConstants.ENETDOWN))
        assertKind(Problem.OFFLINE, ConnectException("failed to connect"))
    }

    @Test
    fun busyOrRefusingForNow() {
        for (code in listOf(429, 502, 503, 504)) {
            assertKind(Problem.BUSY, HttpException(code, "https://overpass-api.de/api/interpreter?data=x", "busy"))
            assertKind(Problem.BUSY, HttpStatusException(code, "range read"))
        }
        assertKind(Problem.BUSY, OsmRefusedException(429, ""))
        assertKind(Problem.OTHER, HttpException(500, "https://x", misleading))
        assertKind(Problem.OTHER, HttpException(403, "https://x", ""))
    }

    @Test
    fun nothingThere() {
        assertKind(Problem.NOTHING_THERE, HttpException(404, "https://x", misleading))
        assertKind(Problem.NOTHING_THERE, HttpStatusException(410, "gone"))
    }

    @Test
    fun notOnThePhone() {
        assertKind(Problem.NOT_ON_PHONE, FileNotFoundException("/data/places/nl.db"))
        assertKind(Problem.NOT_ON_PHONE, NoSuchFileException("/data/places/nl.db"))
        // there but refused: not missing
        val refused = FileNotFoundException("open failed: EACCES").apply { initCause(ErrnoException("open", OsConstants.EACCES)) }
        assertEquals(Problem.OTHER, Problem.of(refused))
    }

    @Test
    fun anythingElse() {
        assertKind(Problem.OTHER, IllegalStateException(misleading))
        assertKind(Problem.OTHER, IOException(misleading))
    }

    @Test
    fun theMostParticularKindWins() {
        // a switched-off source fails as an IOException at the name lookup: it is the person's choice, not the network
        assertEquals(Problem.SWITCHED_OFF, Problem.of(UnknownHostException("x").apply { initCause(SwitchedOffException("osm", "x")) }))
        // a damaged download that also lost its connection is damaged
        assertEquals(Problem.DAMAGED, Problem.of(PackDownloader.ChecksumException("x").apply { initCause(SocketException("reset")) }))
    }

    @Test
    fun aFailureKeepsItsExceptionAndItsRawTextApart() {
        val f = Failure(IOException("could not get the region", HttpException(503, "https://h/x?key=secret", "Too busy")))
        assertEquals(Problem.BUSY, f.kind)
        assertTrue(f.details, f.details.contains("HTTP 503"))
        assertFalse("the query stays out of the details", f.details.contains("secret"))
        val en = KitWords.res("en")
        assertFalse(f.kind.words(en).contains("503"))
    }

    @Test
    fun everyKindHasItsWordsAndANextStep() {
        for (lang in KitWords.languages) {
            val res = KitWords.res(lang)
            val said = Problem.entries.map { it.words(res) }
            assertEquals("$lang: each kind its own words", said.size, said.toSet().size)
            val next = Problem.entries.map { it.next(res) }
            assertEquals("$lang: each kind its own next step: $next", next.size, next.toSet().size)
            for (k in Problem.entries) {
                assertTrue("$k in $lang", k.words(res).isNotBlank() && k.next(res).isNotBlank())
                // a next step that names a Settings row gives its name, never the bare %1$s
                assertFalse("$k in $lang: ${k.next(res)}", "%" in k.next(res))
                assertTrue("$k: ${k.symbol}", hasSymbol(k.symbol))
            }
        }
        val en = KitWords.res("en")
        assertEquals("No connection", Problem.OFFLINE.words(en))
        assertEquals("Switch it on under Data sources & keys", Problem.SWITCHED_OFF.next(en))
        assertEquals("Add one under Data sources & keys", Problem.NEEDS_KEY.next(en))
        assertEquals("Voeg er een toe onder Gegevensbronnen & sleutels", Problem.NEEDS_KEY.next(KitWords.res("nl")))
        assertEquals("Le serveur est surchargé", Problem.BUSY.words(KitWords.res("fr")))
        assertEquals("Keine Verbindung", Problem.OFFLINE.words(KitWords.res("de")))
        assertEquals("De server gaf geen antwoord", Problem.NO_ANSWER.words(KitWords.res("nl")))
        KitWords.assertInFourLanguages("strings_kit_problem.xml")
    }
}
