package app.atlas.services

import app.atlas.providers.Overpass
import app.atlas.testing.testServices
import app.atlas.ui.mine.SourcesModel
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertSame
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * The clients [MapData] really sends with, Overpass's ([MapData.client]: the windows and their diffs) and the packs'
 * ([MapData.packsClient]: the packs' list and every region download): long reads, no call timeout (OkHttp's covers the
 * body, and a region pack is tens of megabytes), 330 s between bytes, out of the shared 64 MB cache; and otherwise their
 * view's own client, so the stamp and the gate stay first and the lookup, the proxies and the sockets are the gate's.
 */
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [34])
class MapDataClientsTest {
    @Test
    fun theMapsLongReadClientsAreTheirViewsWithLongReadsAndNoCache() {
        val services = testServices()
        try {
            val data = MapData(services)
            for ((name, client, view) in listOf(
                Triple("Overpass's", data.client, services.http(Overpass.INFO.id).client),
                Triple("the packs'", data.packsClient, services.http(SourcesModel.ATLAS_PACKS.id).client),
            )) longReadsOf(name, client, view)
        } finally {
            services.close()
        }
    }

    private fun longReadsOf(name: String, client: OkHttpClient, view: OkHttpClient) {
        assertEquals("$name: no call timeout", 0, client.callTimeoutMillis)
        assertEquals("$name: 330 s between bytes", 330_000, client.readTimeoutMillis)
        assertNull("$name: out of the shared cache", client.cache)
        assertEquals("$name: the view's interceptors, the stamp and the gate first", view.interceptors, client.interceptors)
        assertEquals("$name: the view's network interceptors", view.networkInterceptors, client.networkInterceptors)
        assertSame("$name: the gated lookup", view.dns, client.dns)
        assertSame("$name: the gated proxy selector", view.proxySelector, client.proxySelector)
        assertEquals("$name: no proxy of its own", view.proxy, client.proxy)
        assertSame("$name: the view's sockets", view.socketFactory, client.socketFactory)
        assertSame("$name: the view's pool", view.connectionPool, client.connectionPool)
    }
}
