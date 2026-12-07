package app.atlas.ui.mine.offline

import android.content.res.Resources
import android.system.ErrnoException
import android.system.OsConstants
import androidx.work.Constraints
import androidx.work.Data
import androidx.work.NetworkType
import androidx.work.WorkInfo
import app.atlas.services.RegionLayer
import app.atlas.ui.kit.Failure
import app.atlas.ui.kit.KitWords
import app.atlas.ui.kit.Problem
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.IOException
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import java.time.ZoneId
import java.time.ZoneOffset
import java.time.ZonedDateTime
import java.util.UUID

/**
 * M1 to M4: a region's card says what WorkManager's record, the network, the setting and the space say, with no flag in
 * memory, so it says the same after the process died and came back; each reason a test, its words in four languages.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class DownloadWaitTest {
    private val now = 1_800_000_000_000L
    private val queued = WorkFacts(WorkFacts.Run.QUEUED, wifiOnly = true, attempt = 0, nextRunAt = null, stop = WorkFacts.Stop.NONE)
    private val wifi = DownloadFacts(queued, online = true, metered = false, complete = false)

    private fun of(f: DownloadFacts) = DownloadWait.of(f, now)

    @Test
    fun waitingForWifiOnlyWhenWifiOnlyHoldsItOnMobileData() {
        assertEquals(DownloadWait.WaitingForWifi(640_000_000, guess = false), of(wifi.copy(metered = true, bytesLeft = 640_000_000)))
        assertEquals("the guess goes with the size", DownloadWait.WaitingForWifi(12_000_000, guess = true), of(wifi.copy(metered = true, bytesLeft = 12_000_000, guess = true)))
        // "Wi-Fi only" off when it was queued (or "Download now"): on mobile data it is not waiting for Wi-Fi
        assertEquals(DownloadWait.Queued, of(wifi.copy(work = queued.copy(wifiOnly = false), metered = true)))
        assertEquals("on Wi-Fi it waits for nothing of the network's", DownloadWait.Queued, of(wifi))
    }

    @Test
    fun waitingForAConnection() {
        // airplane mode, "Wi-Fi only" on or off: a connection, not Wi-Fi, is what it waits for
        assertEquals(DownloadWait.WaitingForConnection, of(wifi.copy(online = false)))
        assertEquals(DownloadWait.WaitingForConnection, of(wifi.copy(work = queued.copy(wifiOnly = false), online = false)))
        assertEquals(DownloadWait.WaitingForConnection, of(wifi.copy(work = queued.copy(stop = WorkFacts.Stop.CONNECTIVITY, attempt = 1), online = false)))
    }

    @Test
    fun notEnoughSpaceBeforeItIsQueuedWhileQueuedAndWhenItStopsForIt() {
        // on an 8 GB volume Android keeps 400 MB: 1.8 GB left and 500 MB free needs 1.7 GB more
        val small = 8_000_000_000L
        assertEquals("checked before it is queued", DownloadWait.NoSpace(1_700_000_000, queued = false), of(wifi.copy(work = null, bytesLeft = 1_800_000_000, freeBytes = 500_000_000, volumeBytes = small)))
        assertEquals("queued", DownloadWait.NoSpace(1_700_000_000, queued = true), of(wifi.copy(bytesLeft = 1_800_000_000, freeBytes = 500_000_000, volumeBytes = small)))
        assertEquals("the system's low-storage stop", DownloadWait.NoSpace(null, queued = true), of(wifi.copy(work = queued.copy(stop = WorkFacts.Stop.STORAGE, attempt = 1))))
        val full = Failure(IOException("write failed", ErrnoException("write", OsConstants.ENOSPC)))
        assertEquals("a run that ran out of room", DownloadWait.NoSpace(null, queued = false), of(wifi.copy(work = queued.copy(run = WorkFacts.Run.FAILED, attempt = 5), failure = full)))
        assertEquals("and so after the process died", DownloadWait.NoSpace(null, queued = false), of(wifi.copy(work = queued.copy(run = WorkFacts.Run.FAILED, kind = Problem.NO_SPACE))))
        assertEquals("room enough", DownloadWait.Queued, of(wifi.copy(bytesLeft = 400_000_000, freeBytes = 900_000_000, volumeBytes = small)))
    }

    /**
     * The work needs storage that is not low, so it needs its bytes left and the room Android keeps once they are
     * written (the smaller of 5 % of the volume and 500 MiB): where less is free it waits for space, never "queued", and
     * the space it asks for counts both.
     */
    @Test
    fun theSpaceItNeedsCountsTheRoomAndroidKeeps() {
        val phone = 64_000_000_000L
        // 300 MB and Android's 500 MiB (524 288 000 bytes) is 824 288 000
        assertEquals("300 MB left, 450 MB free on 64 GB", DownloadWait.NoSpace(374_288_000, queued = true), of(wifi.copy(bytesLeft = 300_000_000, freeBytes = 450_000_000, volumeBytes = phone)))
        assertEquals("2 GB free", DownloadWait.Queued, of(wifi.copy(bytesLeft = 300_000_000, freeBytes = 2_000_000_000, volumeBytes = phone)))
        assertEquals("checked before it is queued", DownloadWait.NoSpace(374_288_000, queued = false), of(wifi.copy(work = null, bytesLeft = 300_000_000, freeBytes = 450_000_000, volumeBytes = phone)))
        assertEquals("the volume not known: the most Android keeps", DownloadWait.NoSpace(374_288_000, queued = true), of(wifi.copy(bytesLeft = 300_000_000, freeBytes = 450_000_000)))
        // a small volume keeps 5 %: 400 MB of 8 GB
        val small = 8_000_000_000L
        assertEquals(DownloadWait.NoSpace(50_000_000, queued = true), of(wifi.copy(bytesLeft = 300_000_000, freeBytes = 650_000_000, volumeBytes = small)))
        assertEquals(DownloadWait.Queued, of(wifi.copy(bytesLeft = 300_000_000, freeBytes = 750_000_000, volumeBytes = small)))
        // the size not known: held where the storage is low already, with no figure
        assertEquals(DownloadWait.NoSpace(null, queued = true), of(wifi.copy(freeBytes = 300_000_000, volumeBytes = phone)))
        assertEquals(DownloadWait.Queued, of(wifi.copy(freeBytes = 2_000_000_000, volumeBytes = phone)))
        // nothing left to fetch needs no room: a failed update of a region on the phone keeps its cause
        val f = Failure(SocketTimeoutException("timeout"))
        assertEquals(DownloadWait.Failed(Problem.NO_ANSWER, f), of(wifi.copy(work = null, complete = true, failure = f, bytesLeft = 0, freeBytes = 100_000_000, volumeBytes = phone)))
        assertEquals("needs 374\u00A0MB more space", DownloadWords.chip(KitWords.res("en"), DownloadWait.NoSpace(374_288_000, queued = true), twelve = false, zone = ZoneId.of("Europe/Amsterdam")))
    }

    @Test
    fun tryingAgainAtTheNextTrysTime() {
        val retry = queued.copy(wifiOnly = false, attempt = 2, nextRunAt = now + 300_000)
        assertEquals(DownloadWait.RetryAt(now + 300_000), of(wifi.copy(work = retry)))
        assertEquals("the time passed: Android starts it when it will", DownloadWait.Queued, of(wifi.copy(work = retry.copy(nextRunAt = now - 1))))
    }

    @Test
    fun stoppedByTheSystemGoesOnByItself() {
        assertEquals(DownloadWait.StoppedBySystem, of(wifi.copy(work = queued.copy(wifiOnly = false, attempt = 1, stop = WorkFacts.Stop.SYSTEM))))
    }

    @Test
    fun stoppedWithItsCauseOnlyWhenTheTriesAreSpent() {
        val f = Failure(SocketTimeoutException("timeout"))
        // the engine's failure kept in memory, but WorkManager will run it again: not "stopped"
        val retrying = wifi.copy(work = queued.copy(wifiOnly = false, attempt = 1, nextRunAt = now + 60_000), failure = f)
        assertEquals(DownloadWait.RetryAt(now + 60_000), of(retrying))
        assertEquals(DownloadWait.Failed(Problem.NO_ANSWER, f), of(wifi.copy(work = queued.copy(run = WorkFacts.Run.FAILED, attempt = 5, kind = Problem.NO_ANSWER), failure = f)))
        assertEquals("a failed update of a region on the phone", DownloadWait.Failed(Problem.NO_ANSWER, f), of(wifi.copy(work = null, complete = true, failure = f)))
    }

    @Test
    fun afterTheProcessDiedTheRecordStillSaysWhatIsTrue() {
        // no progress and no failure in memory: a queued download is still waiting for Wi-Fi, not "stopped"
        assertEquals(DownloadWait.WaitingForWifi(null, false), of(DownloadFacts(queued, online = true, metered = true, complete = false)))
        // a running one runs, though the engine's own flag still says it was only asked for
        assertEquals(DownloadWait.Running(RegionProgress(null, 0f)), of(DownloadFacts(queued.copy(run = WorkFacts.Run.RUNNING), online = true, metered = false, complete = false, progress = RegionProgress(null, 0f, waiting = true))))
        // and a failed one keeps its cause, from the record
        assertEquals(DownloadWait.Failed(Problem.OFFLINE, null), of(DownloadFacts(queued.copy(run = WorkFacts.Run.FAILED, kind = Problem.OFFLINE), online = true, metered = false, complete = false)))
        assertEquals("a record from before the kind was kept", DownloadWait.Failed(Problem.OTHER, null), of(DownloadFacts(queued.copy(run = WorkFacts.Run.FAILED), online = true, metered = false, complete = false)))
    }

    @Test
    fun runningAndBuilding() {
        val p = RegionProgress(RegionLayer.PLACES, 0.4f)
        val run = queued.copy(run = WorkFacts.Run.RUNNING)
        assertEquals(DownloadWait.Running(p), of(wifi.copy(work = run, progress = p)))
        assertEquals(DownloadWait.Building, of(wifi.copy(work = run, progress = RegionProgress(RegionLayer.MAP, 0f), building = true)))
    }

    @Test
    fun nothingAskedDoneOrStoppedByThePerson() {
        assertEquals(DownloadWait.None, of(DownloadFacts(null, online = true, metered = false, complete = true)))
        assertEquals(DownloadWait.None, of(DownloadFacts(queued.copy(run = WorkFacts.Run.SUCCEEDED), online = true, metered = false, complete = true)))
        assertEquals(DownloadWait.Stopped, of(DownloadFacts(queued.copy(run = WorkFacts.Run.CANCELLED), online = true, metered = false, complete = false)))
        assertEquals(DownloadWait.Stopped, of(DownloadFacts(null, online = true, metered = false, complete = false)))
    }

    private fun info(
        state: WorkInfo.State,
        network: NetworkType,
        attempt: Int = 0,
        next: Long = Long.MAX_VALUE,
        stop: Int = WorkInfo.STOP_REASON_NOT_STOPPED,
        tags: Set<String> = setOf(WorkRegionScheduler.TAG),
        output: Data = Data.EMPTY,
    ) = WorkInfo(UUID.randomUUID(), state, tags, output, Data.EMPTY, attempt, 0, Constraints.Builder().setRequiredNetworkType(network).build(), 0L, null, next, stop)

    @Test
    fun theRecordReadFromWorkManagersOwn() {
        assertNull(WorkFacts.of(emptyList()))
        val f = WorkFacts.of(listOf(info(WorkInfo.State.SUCCEEDED, NetworkType.CONNECTED), info(WorkInfo.State.ENQUEUED, NetworkType.UNMETERED, attempt = 2, next = now + 5, stop = WorkInfo.STOP_REASON_CONSTRAINT_CONNECTIVITY, tags = setOf(WorkRegionScheduler.TAG, WorkRegionScheduler.UPDATE_TAG))))
        assertEquals(WorkFacts(WorkFacts.Run.QUEUED, wifiOnly = true, attempt = 2, nextRunAt = now + 5, stop = WorkFacts.Stop.CONNECTIVITY, update = true), f)
        assertEquals(true, WorkFacts.of(listOf(info(WorkInfo.State.RUNNING, NetworkType.CONNECTED, tags = setOf(WorkRegionScheduler.TAG, WorkRegionScheduler.NOW_TAG))))?.sentNow)
        assertEquals(WorkFacts.Stop.SYSTEM, WorkFacts.of(listOf(info(WorkInfo.State.ENQUEUED, NetworkType.CONNECTED, stop = WorkInfo.STOP_REASON_FOREGROUND_SERVICE_TIMEOUT)))?.stop)
        assertEquals(WorkFacts.Stop.STORAGE, WorkFacts.of(listOf(info(WorkInfo.State.ENQUEUED, NetworkType.CONNECTED, stop = WorkInfo.STOP_REASON_CONSTRAINT_STORAGE_NOT_LOW)))?.stop)
        assertEquals(WorkFacts.Stop.USER, WorkFacts.of(listOf(info(WorkInfo.State.ENQUEUED, NetworkType.CONNECTED, stop = WorkInfo.STOP_REASON_USER)))?.stop)
        assertEquals(null, WorkFacts.of(listOf(info(WorkInfo.State.ENQUEUED, NetworkType.CONNECTED)))?.nextRunAt)
        assertEquals("the newest finished", WorkFacts.Run.FAILED, WorkFacts.of(listOf(info(WorkInfo.State.SUCCEEDED, NetworkType.CONNECTED), info(WorkInfo.State.FAILED, NetworkType.CONNECTED)))?.run)
    }

    @Test
    fun aFailedRunLeavesItsKindInTheRecord() {
        fun kindAfter(e: Throwable?) = WorkFacts.of(listOf(info(WorkInfo.State.FAILED, NetworkType.CONNECTED, output = WorkFacts.failureOutput(e))))?.kind
        assertEquals(Problem.OFFLINE, kindAfter(IOException("could not fetch", UnknownHostException("packs.example"))))
        assertEquals(Problem.NO_SPACE, kindAfter(IOException("write failed", ErrnoException("write", OsConstants.ENOSPC))))
        assertEquals(Problem.OTHER, kindAfter(null))
        assertNull("a kind this Atlas does not know", WorkFacts.of(listOf(info(WorkInfo.State.FAILED, NetworkType.CONNECTED, output = Data.Builder().putString(WorkFacts.KIND, "GONE_NOW").build())))?.kind)
    }

    @Test
    fun theWordsOfEachStateInFourLanguages() {
        val zone = ZoneId.of("Europe/Amsterdam")
        // 13:05 UTC is 14:05 in Amsterdam on 1 Dec
        val at = ZonedDateTime.of(2026, 12, 1, 13, 5, 0, 0, ZoneOffset.UTC).toInstant().toEpochMilli()
        val en = KitWords.res("en")
        fun chip(w: DownloadWait, twelve: Boolean = false, res: Resources = en) = DownloadWords.chip(res, w, twelve, zone)
        fun detail(w: DownloadWait, res: Resources = en) = DownloadWords.detail(res, w)
        assertEquals("waiting for Wi-Fi", chip(DownloadWait.WaitingForWifi(null, false)))
        assertEquals("waiting for a connection", chip(DownloadWait.WaitingForConnection))
        assertEquals("needs 1.3 GB more space", chip(DownloadWait.NoSpace(1_300_000_000, queued = true)))
        assertEquals("not enough space", chip(DownloadWait.NoSpace(null, queued = false)))
        assertEquals("Free some space and it goes on by itself.", detail(DownloadWait.NoSpace(null, queued = true)))
        assertEquals("Free some space, then try again", detail(DownloadWait.NoSpace(null, queued = false)))
        assertEquals("trying again at 14:05", chip(DownloadWait.RetryAt(at)))
        assertEquals("trying again at 2:05 pm", chip(DownloadWait.RetryAt(at), twelve = true))
        assertEquals("paused by Android", chip(DownloadWait.StoppedBySystem))
        assertEquals("It goes on by itself when Android lets it.", detail(DownloadWait.StoppedBySystem))
        assertEquals("queued", chip(DownloadWait.Queued))
        assertEquals("Android starts it when it can.", detail(DownloadWait.Queued))
        assertEquals("building on this phone", chip(DownloadWait.Building))
        val noAnswer = DownloadWait.Failed(Problem.NO_ANSWER, Failure(SocketTimeoutException("x")))
        assertEquals("stopped", chip(noAnswer))
        assertEquals("The server didn’t answer · Try again in a moment", detail(noAnswer))
        assertEquals("from the record alone", "No connection · Try again once you are online", detail(DownloadWait.Failed(Problem.OFFLINE, null)))
        assertEquals("no details to point at", "Something went wrong", detail(DownloadWait.Failed(Problem.OTHER, null)))
        assertEquals("stopped", chip(DownloadWait.Stopped))
        assertNull(chip(DownloadWait.Running(RegionProgress(null, 0.5f))))
        assertNull(chip(DownloadWait.None))
        assertNull(detail(DownloadWait.WaitingForWifi(1, false)))
        assertEquals("wacht op wifi", chip(DownloadWait.WaitingForWifi(null, false), res = KitWords.res("nl")))
        assertEquals("neuer Versuch um 14:05", chip(DownloadWait.RetryAt(at), res = KitWords.res("de")))
        assertEquals("attend une connexion", chip(DownloadWait.WaitingForConnection, res = KitWords.res("fr")))
        assertEquals("il manque 1,3 Go d’espace", chip(DownloadWait.NoSpace(1_300_000_000, queued = true), res = KitWords.res("fr")))
        assertEquals("Download now · at least 12 MB", DownloadWords.downloadNow(en, DownloadWait.WaitingForWifi(12_000_000, guess = true)))
        assertEquals("Download now · 640 MB", DownloadWords.downloadNow(en, DownloadWait.WaitingForWifi(640_000_000, guess = false)))
        assertEquals("Download now", DownloadWords.downloadNow(en, DownloadWait.WaitingForWifi(null, guess = false)))
        KitWords.assertInFourLanguages("strings_mine_waits.xml")
    }

    /** M6: the size left until the time left can be trusted, then the time left; no percentage, nothing at the end. */
    @Test
    fun theCardsOneFigureIsTheSizeLeftThenTheTimeLeft() {
        val en = KitWords.res("en")
        assertEquals("120\u00A0MB left", DownloadWords.figure(en, null, 120_000_000))
        assertEquals("at least 12\u00A0MB left", DownloadWords.figure(en, null, 12_000_000, guess = true))
        assertEquals("the time, once it can be trusted", "about 2\u00A0min left", DownloadWords.figure(en, 125, 120_000_000))
        assertEquals("of a size that is a guess, never a time", "at least 12\u00A0MB left", DownloadWords.figure(en, 125, 12_000_000, guess = true))
        assertNull("nor a time alone", DownloadWords.figure(en, 125, null, guess = true))
        assertNull("nothing left to count", DownloadWords.figure(en, null, 0))
        assertNull(DownloadWords.figure(en, null, null))
        assertEquals("nog 120\u00A0MB", DownloadWords.figure(KitWords.res("nl"), null, 120_000_000))
        assertEquals("noch mindestens 1,3\u00A0GB", DownloadWords.figure(KitWords.res("de"), null, 1_300_000_000, guess = true))
        assertEquals("encore environ 2\u00A0min", DownloadWords.figure(KitWords.res("fr"), 125, null))
    }

    @Test
    fun tryAgainOnlyWhereNothingIsQueuedToRunItAndEachActionNamedForWhatItDoes() {
        val all = listOf(
            DownloadWait.None, DownloadWait.Running(RegionProgress(null, 0f)), DownloadWait.Building, DownloadWait.WaitingForWifi(1, false),
            DownloadWait.WaitingForConnection, DownloadWait.NoSpace(1, queued = true), DownloadWait.NoSpace(1, queued = false),
            DownloadWait.RetryAt(now), DownloadWait.StoppedBySystem, DownloadWait.Queued, DownloadWait.Failed(Problem.OTHER, null), DownloadWait.Stopped,
        )
        val ended = setOf(DownloadWait.NoSpace(1, queued = false), DownloadWait.Failed(Problem.OTHER, null))
        for (w in all) assertEquals("$w", w in ended, DownloadAction.TRY_AGAIN in DownloadWords.actions(w))
        for (w in all) assertEquals("$w: none to cancel once it ended", w !in ended && w != DownloadWait.None && w != DownloadWait.Stopped, DownloadAction.CANCEL in DownloadWords.actions(w))
        assertEquals(listOf(DownloadAction.TRY_NOW, DownloadAction.CANCEL), DownloadWords.actions(DownloadWait.RetryAt(now)))
        assertEquals(listOf(DownloadAction.DOWNLOAD_NOW, DownloadAction.CANCEL), DownloadWords.actions(DownloadWait.WaitingForWifi(1, false)))
        assertEquals(listOf(DownloadAction.DOWNLOAD_REST), DownloadWords.actions(DownloadWait.Stopped))
        // "Download now" only where Wi-Fi is what it waits for
        for (w in all) assertEquals("$w", w is DownloadWait.WaitingForWifi, DownloadAction.DOWNLOAD_NOW in DownloadWords.actions(w))
    }

    @Test
    fun theSettingMovesWhatIsQueued() {
        val waiting = queued // Wi-Fi only, queued
        assertEquals("switched off: it goes on now", false, wifiOnlyFor(waiting, setting = false, metered = true))
        assertNull("switched off while it runs on Wi-Fi: left to run", wifiOnlyFor(waiting.copy(run = WorkFacts.Run.RUNNING), setting = false, metered = false))
        val any = queued.copy(wifiOnly = false)
        assertEquals("switched on: a queued one waits for Wi-Fi", true, wifiOnlyFor(any, setting = true, metered = false))
        assertEquals("switched on: one running on mobile data stops to wait", true, wifiOnlyFor(any.copy(run = WorkFacts.Run.RUNNING), setting = true, metered = true))
        assertNull("but not one running on Wi-Fi", wifiOnlyFor(any.copy(run = WorkFacts.Run.RUNNING), setting = true, metered = false))
        assertNull("nor one the person sent with Download now", wifiOnlyFor(any.copy(sentNow = true, run = WorkFacts.Run.RUNNING), setting = true, metered = true))
        assertNull("nor one queued so", wifiOnlyFor(any.copy(sentNow = true), setting = true, metered = true))
        assertNull("nothing where the record matches the setting", wifiOnlyFor(waiting, setting = true, metered = true))
        assertNull(wifiOnlyFor(null, setting = false, metered = true))
        assertNull(wifiOnlyFor(waiting.copy(run = WorkFacts.Run.FAILED), setting = false, metered = true))
    }
}
