package app.atlas.services

import app.atlas.Services
import app.atlas.geo.LatLon
import app.atlas.providers.BnetzaChargers
import app.atlas.providers.ChargerIndex
import app.atlas.providers.NdwChargers
import app.atlas.providers.OsmChargers
import app.atlas.providers.Overpass
import app.atlas.providers.ProviderState
import app.atlas.route.Corridor
import app.atlas.testing.TestNetwork
import app.atlas.testing.testServices
import app.atlas.ui.mine.charge.ChargeRepository
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.File
import java.time.Instant
import java.time.temporal.ChronoUnit

/**
 * A charger source switched off is counted as held back only where asking it now would have sent a request, in a plan
 * ([Services.chargerSource]) as on the Charge screen ([ChargeRepository.load]): a server's source only while the phone is
 * online; a national register only where the search or the corridor reaches its country and its download is due (the copy
 * stale or missing, on Wi-Fi). Every source is off in each case, so nothing is ever sent; Overpass too, which the Charge
 * screen's places would otherwise ask.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class ChargersHeldBackTest {
    private val amsterdam = LatLon(52.3744, 4.8839)
    private val inAmsterdam = Corridor(listOf(LatLon(52.37, 4.88), LatLon(52.38, 4.90)), 2_000.0)
    private val toCologne = Corridor(listOf(LatLon(52.37, 4.88), LatLon(51.44, 5.48), LatLon(50.94, 6.96)), 2_000.0)

    private enum class Ask { PLAN, SCREEN }

    /**
     * What each charger source was counted held back for one [ask], with every source and Overpass off, on [network]
     * (offline without one), and the Dutch register's copy fetched at [ndwFetched] (none without one).
     */
    private fun heldBack(ask: Ask, network: TestNetwork?, ndwFetched: Instant? = null, corridor: Corridor = inAmsterdam): Map<String, Long> = runBlocking {
        val services = testServices(network = network)
        try {
            if (ndwFetched != null) keepNdw(services, ndwFetched)
            val chargers = services.chargers.filter { it.state() == ProviderState.READY }.map { it.id }
            assertTrue(chargers.toString(), chargers.containsAll(listOf(OsmChargers.INFO.id, NdwChargers.ID, BnetzaChargers.ID)))
            val off = chargers.toSet() + Overpass.INFO.id
            services.settings.set(SettingsKeys.PROVIDERS_OFF, off)
            withTimeout(5_000) { while (services.sourcesOff() != off) delay(10) }
            when (ask) {
                Ask.PLAN -> services.chargerSource.chargersNear(corridor, 50.0, emptySet())
                Ask.SCREEN -> ChargeRepository(services).load(corridor.line.first(), 5_000.0)
            }
            assertTrue("nothing was sent: ${services.asked.all()}", services.asked.all().values.all { it.sent == 0L })
            chargers.associateWith { services.asked.of(it).refused }
        } finally {
            services.close()
        }
    }

    /** The Dutch register as its download leaves it: the index and the record of when it came. */
    private fun keepNdw(services: Services, fetched: Instant) {
        val dir = services.dirs.providers.apply { mkdirs() }
        File(dir, "${NdwChargers.ID}-chargers.tsv.gz").outputStream().use { ChargerIndex(emptyList(), NdwChargers.INFO).write(it) }
        File(dir, "${NdwChargers.ID}-chargers.meta").writeText("url=https://example.org/ndw\nfetched=$fetched\n")
    }

    private val fresh get() = Instant.now().minus(1, ChronoUnit.HOURS)
    private val stale get() = Instant.now().minus(8, ChronoUnit.DAYS)

    @Test
    fun theGermanRegisterOffIsNotCountedInAmsterdam() {
        for (ask in Ask.entries) assertEquals("$ask", 0L, heldBack(ask, TestNetwork())[BnetzaChargers.ID])
    }

    @Test
    fun aPlanThatCrossesIntoGermanyCountsTheGermanRegisterOnce() {
        assertEquals("no copy yet, on Wi-Fi: its download would start", 1L, heldBack(Ask.PLAN, TestNetwork(), corridor = toCologne)[BnetzaChargers.ID])
        assertEquals("on mobile data it would wait", 0L, heldBack(Ask.PLAN, TestNetwork(metered = true), corridor = toCologne)[BnetzaChargers.ID])
    }

    @Test
    fun theDutchRegisterOffIsCountedOnlyWhereItsDownloadIsDue() {
        for (ask in Ask.entries) {
            assertEquals("$ask: a fresh copy answers", 0L, heldBack(ask, TestNetwork(), fresh)[NdwChargers.ID])
            assertEquals("$ask: a stale copy on Wi-Fi is downloaded again", 1L, heldBack(ask, TestNetwork(), stale)[NdwChargers.ID])
            assertEquals("$ask: a stale copy on mobile data waits", 0L, heldBack(ask, TestNetwork(metered = true), stale)[NdwChargers.ID])
            assertEquals("$ask: no copy yet, on Wi-Fi", 1L, heldBack(ask, TestNetwork())[NdwChargers.ID])
        }
    }

    @Test
    fun theOpenStreetMapChargersOffAreCountedOnlineNotOffline() {
        for (ask in Ask.entries) {
            assertEquals("$ask online", 1L, heldBack(ask, TestNetwork())[OsmChargers.INFO.id])
            assertEquals("$ask offline", 0L, heldBack(ask, TestNetwork(online = false))[OsmChargers.INFO.id])
            assertEquals("$ask with no network at all", 0L, heldBack(ask, null)[OsmChargers.INFO.id])
        }
    }
}
