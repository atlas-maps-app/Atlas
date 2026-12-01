package app.atlas.services

import app.atlas.Services
import app.atlas.geo.BBox
import app.atlas.geo.LatLon
import app.atlas.model.Place
import app.atlas.providers.Mangrove
import app.atlas.providers.OpenAddresses
import app.atlas.providers.Overpass
import app.atlas.testing.TestNetwork
import app.atlas.testing.TempFiles
import app.atlas.testing.testServices
import app.atlas.ui.mine.streetsAround
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import java.io.File

/**
 * The callers that read a switch and then make no request, each through its own code, as the app wires it: a region's
 * import with OpenAddresses off ([app.atlas.ui.mine.MineHub]), the Layers screen's streets with Overpass off, and the
 * search's ratings with Mangrove off through [Services.areaRatings]. Each is counted held back once, under its source.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class HeldBackCallersTest {
    private suspend fun Services.switch(off: Set<String>) {
        settings.set(SettingsKeys.PROVIDERS_OFF, off.takeIf { it.isNotEmpty() })
        withTimeout(5_000) { while (sourcesOff() != off) delay(10) }
    }

    @Test
    fun aRegionsImportWithOpenAddressesOffHoldsItBackOnce() = runBlocking {
        val services = testServices()
        try {
            // Overpass off too, so the import's tiles fail at once and nothing goes out
            services.switch(setOf(OpenAddresses.ID, Overpass.INFO.id))
            val target = File(TempFiles.dir("import"), "places.db")
            runCatching { services.mine.deps().importPlaces(BBox(4.88, 52.37, 4.89, 52.38), "Test", target) { } }
            assertEquals(1L, services.asked.of(OpenAddresses.ID).refused)
            assertEquals(0L, services.asked.of(OpenAddresses.ID).sent)
        } finally {
            services.close()
        }
    }

    @Test
    fun theLayersScreensStreetsWithOverpassOffAreHeldBackOnceAndNotOffline() = runBlocking {
        val network = TestNetwork()
        val services = testServices(network = network)
        try {
            services.switch(setOf(Overpass.INFO.id))
            assertNull(streetsAround(services, Services.WESTERKERK))
            assertEquals(1L, services.asked.of(Overpass.INFO.id).refused)
            network.online.value = false
            assertNull(streetsAround(services, Services.WESTERKERK))
            assertEquals("offline it asks nothing, switch or no switch", 1L, services.asked.of(Overpass.INFO.id).refused)
            assertEquals(0L, services.asked.of(Overpass.INFO.id).sent)
        } finally {
            services.close()
        }
    }

    @Test
    fun theSearchsRatingsWithMangroveOffAreHeldBackThroughTheAppsOwnWiring() = runBlocking {
        val services = testServices(network = TestNetwork())
        try {
            services.switch(setOf(Mangrove.ID))
            services.areaRatings.rate(listOf(Place(null, LatLon(52.3744, 4.8839), mapOf("name" to "Here"))))
            assertEquals(1L, services.asked.of(Mangrove.ID).refused)
            assertEquals(0L, services.asked.of(Mangrove.ID).sent)
        } finally {
            services.close()
        }
    }
}
