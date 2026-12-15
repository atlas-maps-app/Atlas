package app.atlas

import android.app.ActivityManager
import android.content.Context
import androidx.datastore.preferences.core.PreferenceDataStoreFactory
import app.atlas.geo.LatLon
import app.atlas.model.Place
import app.atlas.net.OverpassServers
import app.atlas.providers.ChargerFilters
import app.atlas.providers.ChargerMerge
import app.atlas.providers.BnetzaChargers
import app.atlas.providers.ChargerProvider
import app.atlas.providers.FailoverGeocoder
import app.atlas.providers.FoursquareRatings
import app.atlas.providers.Geocoder
import app.atlas.providers.Http
import app.atlas.providers.Mangrove
import app.atlas.providers.NdwChargers
import app.atlas.providers.Nominatim
import app.atlas.providers.OpenAddresses
import app.atlas.providers.OpenChargeMap
import app.atlas.providers.OsmChargers
import app.atlas.providers.Overpass
import app.atlas.providers.OverpassException
import app.atlas.providers.Photon
import app.atlas.providers.ProviderState
import app.atlas.providers.RatingsAggregator
import app.atlas.providers.SwitchedOffException
import app.atlas.providers.TripAdvisorRatings
import app.atlas.providers.Weather
import app.atlas.providers.YelpRatings
import app.atlas.route.BRouterRouter
import app.atlas.route.ChargerSource
import app.atlas.route.EvPlanner
import app.atlas.route.MultiRouter
import app.atlas.route.OverpassRestrictionSource
import app.atlas.route.Router
import app.atlas.route.SegmentStore
import app.atlas.route.WaterRouter
import app.atlas.search.NationalParks
import app.atlas.search.PlaceSource
import app.atlas.search.PlaceStore
import app.atlas.search.Regions
import app.atlas.search.SearchEngine
import app.atlas.search.StoreVersionException
import app.atlas.services.Connectivity
import app.atlas.services.DemoLocationSource
import app.atlas.services.FixedConnectivity
import app.atlas.services.KeyStore
import app.atlas.services.LayeredPlaceFinder
import app.atlas.services.AndroidLocationSource
import app.atlas.services.NoVoice
import app.atlas.services.PlaceCache
import app.atlas.services.PlaceFinder
import app.atlas.services.RegionManager
import app.atlas.services.SavedCamera
import app.atlas.services.SettingsKeys
import app.atlas.services.SettingsStore
import app.atlas.services.SwitchableLocation
import app.atlas.services.StoreCare
import app.atlas.services.SystemConnectivity
import app.atlas.tiles.FileMoves
import app.atlas.ui.mine.SourcesModel
import app.atlas.services.Voice
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Deferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.async
import kotlinx.coroutines.cancel
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeoutOrNull
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import java.io.File
import java.nio.file.Files
import java.nio.file.attribute.BasicFileAttributes
import java.time.Clock
import kotlin.time.Duration.Companion.days
import kotlin.time.Duration.Companion.seconds

/** How [Services] is set up: the real app uses the defaults; tests and CI point it elsewhere. */
data class ServicesConfig(
    /** Where files live instead of the app's own folders (tests use a temporary folder). */
    val root: File? = null,
    /** Start at this demo location instead of the phone's (CI: the Westerkerk). */
    val demoLocation: LatLon? = null,
    /** Never touch the network: no Overpass, no providers; screens show their offline states. */
    val offline: Boolean = false,
    /** Place stores to search instead of the downloaded regions' (tests: the Amsterdam extract). */
    val placeStores: List<PlaceSource>? = null,
    /** The time and time zone screens show and reason with (tests: a fixed evening in Amsterdam). */
    val clock: Clock = Clock.systemDefaultZone(),
    /** Wire the map engine to this app's region packs ([MapData]); tests that draw no map leave it off. */
    val mapEngine: Boolean = true,
    /** A router in place of the phone's own (tests: one that needs no routing data). */
    val router: Router? = null,
    /** Nearby places by category in place of the phone's own ([Services.places]; tests: answers of their own). */
    val placeFinder: PlaceFinder? = null,
    /** The weather in place of the public one ([Services.weather]; tests: Open-Meteo's and MET Norway's mocks). */
    val weather: Weather? = null,
    /** Overpass's servers in place of the public ones ([Services.overpass]; tests: a mock). */
    val overpassEndpoints: List<String>? = null,
    /** The network's state in place of the phone's ([Services.connectivity]; tests: online or on mobile data at will). */
    val connectivity: Connectivity? = null,
    /** A file's identity in place of the system's (tests: one the system cannot say). */
    val fileKey: ((File) -> Any?)? = null,
    /** Called with each new store file just before it is attached (tests: a file that goes after the listing). */
    val beforeAttach: ((File) -> Unit)? = null,
)

/**
 * The folders Atlas keeps its data in. What offline use depends on lives in [files], which Android never clears to free
 * space as it may [cache]: the kept forecasts and charger registers ([providers]), the places' pictures ([images]) and
 * the map's windows with the packs' list and indexes ([engine]). Until 30 October they lived in the cache, and a phone
 * short of space could lose its offline map and forecasts to Android. The cache keeps only what comes again by itself:
 * the HTTP cache, the map's noise and today's map's work.
 */
class Dirs(val files: File, val cache: File) {
    val providers = File(files, "providers")
    val images = File(files, "search/images")
    val engine = File(files, "engine")
    val settings = File(files, "settings/settings.preferences_pb")
    val keys = File(files, "settings/keys.preferences_pb")
    val regions = File(files, "regions")
    val places = File(files, "places")
    val segments = File(files, "routing/segments")
    val profiles = File(files, "routing/profiles")
    val http = File(cache, "http")
    val edits = File(files, "edits/queue.json")
    val osmAccount = File(files, "settings/osm.preferences_pb")
}

/**
 * A region's place store this Atlas cannot open, and why ([cause]): one of another version of Atlas ([otherVersion],
 * another store schema), else a damaged file. [bytes] is what it takes with SQLite's files beside it.
 */
class UnreadableStore(
    val file: File,
    val cause: Throwable?,
    val bytes: Long = listOf("", "-wal", "-shm", "-journal").sumOf { File(file.path + it).length() },
) {
    val otherVersion: Boolean get() = cause is StoreVersionException
}

/**
 * Every long-lived object of the app, built lazily on first use, by hand (no DI framework): settings and keys, HTTP,
 * the map's data and the features' (OpenStreetMap: packs on the phone, region stores, Overpass), places, routing,
 * weather, ratings, chargers, location, the voice and the offline regions. Screens reach it through `LocalServices`; features add their own lazily built
 * services here (append-only).
 */
class Services(context: Context, val config: ServicesConfig = ServicesConfig()) : AutoCloseable {
    val context: Context = context.applicationContext ?: context

    /** Work that outlives a screen (downloads, refreshes); cancelled by [close]. */
    val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)

    /** What "now" is for every screen: opening hours, moments, the weather, night mode. */
    val clock: Clock get() = config.clock

    val dirs = Dirs(config.root ?: this.context.filesDir, config.root?.let { File(it, "cache") } ?: this.context.cacheDir)

    val settings: SettingsStore by lazy {
        SettingsStore(PreferenceDataStoreFactory.create(scope = CoroutineScope(scope.coroutineContext + Dispatchers.IO)) { dirs.settings })
    }

    /** Provider keys the user entered; the providers read them as their `Keys`. */
    val keys: KeyStore by lazy {
        KeyStore(PreferenceDataStoreFactory.create(scope = CoroutineScope(scope.coroutineContext + Dispatchers.IO)) { dirs.keys }, scope)
    }

    val connectivity: Connectivity by lazy {
        config.connectivity ?: if (config.offline) FixedConnectivity(online = false) else SystemConnectivity(this.context)
    }

    /**
     * The one HTTP client of the providers, and of the map's clients built on it: shared pool, disk cache, polite per-host
     * limits, and no request to a source the user switched off (Settings · Data).
     */
    private val rootHttp: Http by lazy {
        Http(
            cacheDir = dirs.http, gate = { host, source -> SourcesModel.blockedBy(host, sourcesOff(), named = source) },
            listed = { host, source -> SourcesModel.listedFor(host, source) }, asked = asked,
        )
    }

    /**
     * What the app asked since Atlas started (since this was made), per source: requests sent and refused, when last, and
     * hosts beyond a source's list (the Privacy screen). In memory only; hosts and counts, never a path nor a query.
     */
    val asked: app.atlas.providers.Asked = app.atlas.providers.Asked { clock.millis() }

    private val views = java.util.concurrent.ConcurrentHashMap<String, Http>()

    /**
     * The one HTTP client's view for [source], a provider's id ([SourcesModel.ALL]): every request it sends names that
     * source. A first request to a host no source lists (Panoramax's instances, a mirror) is held back by the source's own
     * switch, where it has one; a redirect's hop to such a host goes, and a listed host is held by its own source.
     * The client without a name is not handed out.
     */
    fun http(source: String): Http = views.getOrPut(source) { rootHttp.of(source) }

    private val sourcesOffNow: StateFlow<Set<String>?> by lazy {
        settings.flow(SettingsKeys.PROVIDERS_OFF, emptySet()).stateIn(scope, SharingStarted.Eagerly, null)
    }

    /** The sources the user switched off, by id; the first ask waits for the settings, so nothing goes out before they are read. */
    fun sourcesOff(): Set<String> = sourcesOffNow.value ?: runBlocking { settings.flow(SettingsKeys.PROVIDERS_OFF, emptySet()).first() }

    /**
     * Whether [source] is switched off, for a caller that then makes no request rather than build one the gate would
     * refuse: where it is, the request not made is counted as held back ([asked]), each time the caller goes to make it,
     * as the gate counts each request it refuses (a retry or a fallback counts again). Ask it only where the request
     * would otherwise be made now; a switch read to draw something is [sourcesOff].
     * [wouldSend] says, where the caller cannot know it beforehand, whether asking now would send a request at all (a
     * register whose copy on the phone answers sends none): counted only where it would.
     */
    fun heldBack(source: String, wouldSend: () -> Boolean = { true }): Boolean =
        (source in sourcesOff()).also { off -> if (off && wouldSend()) asked.refused(source) }

    private val regionVersion = MutableStateFlow(0)

    /** Bumped whenever offline files change, so anything built from them can rebuild. */
    val regionsChanged: StateFlow<Int> = regionVersion.asStateFlow()

    /**
     * Tells every service that offline files changed (a region downloaded, updated or deleted): the map's packs are
     * looked at again at once, on the caller's thread, and [regionsChanged] is told once the stores are synced, however
     * the sync ended, so that whoever counts the regions as it is told finds them as they are (the app maintainer, 30
     * November 2026, batch 8 point 1a: it was told as the sync began on IO, and Ask, the Map home and Eat, which count
     * or rebuild at it, could read the stores as they were); at once where the stores are given
     * ([ServicesConfig.placeStores]). One change told a reload.
     */
    fun reloadRegions() {
        val synced = if (config.placeStores == null) scope.launch(Dispatchers.IO) { syncPlaceStores(placeStores) } else null
        // the map and the features read the regions' own packs too
        if (mapDataLazy.isInitialized()) {
            mapData.packs.rescan()
            app.atlas.mapview.MapEngine.invalidate()
        }
        if (synced == null) regionVersion.update { it + 1 } else synced.invokeOnCompletion { regionVersion.update { it + 1 } }
    }

    /** The saved camera, read once at start so the first frame of the map is already in place. */
    val startCamera: Deferred<SavedCamera?> by lazy {
        scope.async(Dispatchers.IO) { withTimeoutOrNull(1_500) { settings.camera.first() } }
    }

    /** The saved camera if it has been read already, else null (never waits). */
    @OptIn(ExperimentalCoroutinesApi::class)
    fun startCameraNow(): SavedCamera? = startCamera.takeIf { it.isCompleted }?.let { runCatching { it.getCompleted() }.getOrNull() }

    // ---- Places and search ---------------------------------------------------------------------------------------

    private val openStores = HashMap<File, PlaceStore>()

    /** The file each open store was opened on, by the file's own identity (its inode), so a file put in its place is seen. */
    private val openKeys = HashMap<File, Any>()

    private val unreadable = MutableStateFlow<Map<File, UnreadableStore>>(emptyMap())

    /**
     * The store files in `places/` that could not be opened, by file: their regions' cards say so and offer the download
     * again. Looked at again with the files ([reloadRegions]).
     */
    val unreadableStores: StateFlow<Map<File, UnreadableStore>> = unreadable.asStateFlow()

    /**
     * Runs [move], which puts a region's new places file at [file]'s path (an update, or the places taken again), with
     * the store open on the old file closed first and its log (`-wal`, `-shm`) removed, then attaches the new file; no
     * look at the files comes between. Held open across the move, the store went on reading the old, unlinked file
     * until Atlas started again, and its log lay beside the new file, where a process ended with the store open would
     * leave it to be read into the new file (the reviewer, 18 November, finding 2).
     */
    fun replacingPlaceStore(file: File, move: () -> Unit) {
        if (config.placeStores != null) return move()
        // made first, outside the lock: its making takes the lock too (a sync)
        val regions = placeStores
        synchronized(openStores) {
            val path = canonical(file)
            for (f in openStores.keys.filter { canonical(it) == path }) detachStore(f, regions)
            for (suffix in listOf("-wal", "-shm")) File(file.path + suffix).delete()
            try {
                move()
            } finally {
                syncPlaceStores(regions)
                // the store came back before the lock is let go: a count read after its detach and before this, one
                // store short, is not kept either ([counted]; round 1e's C5)
                storesGone++
            }
        }
    }

    private fun canonical(f: File): String = runCatching { f.canonicalPath }.getOrDefault(f.absolutePath)

    /** The file's identity on its disk (device and inode), or null where the system does not say. */
    private fun fileKey(f: File): Any? = if (config.fileKey != null) config.fileKey.invoke(f) else runCatching { Files.readAttributes(f.toPath(), BasicFileAttributes::class.java).fileKey() }.getOrNull()

    /**
     * How many places and addresses the downloaded regions held when [app.atlas.ui.search.HereContext] last asked them,
     * off the main thread; -1 before it has. What a frame that cannot wait reads their answers by, so it touches no
     * store: the first to read [placeStores] opens every region's file (the app maintainer, 18 November 2026, batch 5 A5).
     * -1 again as a region's store goes ([syncPlaceStores]; 19 November 2026, batch 6 B15: a deleted region's state and
     * holidays were read on by the old count till the regions were next asked).
     */
    @Volatile
    internal var regionsCounted: Int = -1

    /**
     * How many times this run a region's store went or came back: each store once it was detached ([detachStore], under
     * [syncPlaceStores]' lock), and each replaced store once its new file is attached ([replacingPlaceStore], under the
     * same lock).
     */
    @Volatile
    internal var storesGone: Int = 0
        private set

    /**
     * Keeps [size] as [regionsCounted], a count of the regions' places made after [gone] stores had gone or come back
     * ([storesGone]), where none went or came back since (the app maintainer, 23 November 2026, batch 7 point 8:
     * [app.atlas.ui.search.HereContext] read the stores' size, then wrote it, so a store let go between had the -1 of
     * its going written over by the count it was in, and a frame read on what the deleted region said). Under
     * [syncPlaceStores]' lock: a count waits while the stores are opened.
     */
    internal fun counted(size: Int, gone: Int) = synchronized(openStores) {
        if (storesGone == gone) regionsCounted = size
    }

    /** The offline place stores of the downloaded regions (`places/<region>.db`), all searched at once. */
    val placeStores: Regions by lazy {
        Regions(config.placeStores.orEmpty()).also { if (config.placeStores == null) syncPlaceStores(it) }
    }

    /**
     * Attaches the store files in `places/` that are new and detaches (and closes) the ones that are gone or were
     * replaced by another file at their path (seen by the file's identity, where the system says it). A store filed
     * under other category rules (an update of Atlas changed them) is attached as it was filed and filed anew in the
     * background, once; one that cannot be opened goes to [unreadableStores].
     *
     * A file moved aside ([FileMoves.moveIn]'s `<id>.db.old`) is found again first: beside its `<id>.db` it is the old
     * one of a move that went in, and goes; beside none, a kill came between the move's two steps and the old one is the
     * good one, so it is moved back and attached (the app maintainer, 30 November, round 1e's point 5). A move under
     * way holds this lock ([replacingPlaceStore]), so no sync finds its `.old` halfway.
     */
    private fun syncPlaceStores(regions: Regions) = synchronized(openStores) {
        for (aside in dirs.places.listFiles { f -> f.name.endsWith(".db.old") }.orEmpty()) {
            val file = File(aside.path.removeSuffix(".old"))
            if (file.exists()) aside.deleteRecursively() else if (aside.isFile) aside.renameTo(file)
        }
        val files = dirs.places.listFiles { f -> f.isFile && f.name.endsWith(".db") }.orEmpty().toSet()
        // gone, or another file at the same path (one written over it outside [replacingPlaceStore]): the store held
        // reads the old, unlinked file until it is closed
        val replaced = openStores.keys.filter { it in files && replacedFile(openKeys[it], fileKey(it)) }
        for (gone in openStores.keys - files + replaced) detachStore(gone, regions)
        val refused = HashMap<File, UnreadableStore>()
        for (f in files - openStores.keys) {
            config.beforeAttach?.invoke(f)
            val key = fileKey(f)
            // a file listed that went before its open (a region deleted, an unreadable store dropped) is not made again
            val opened = runCatching { PlaceStore.open(f, refile = false, create = false) }
            val store = opened.getOrNull()
            if (store == null) {
                if (f.exists()) refused[f] = UnreadableStore(f, opened.exceptionOrNull())
                continue
            }
            openStores[f] = store
            key?.let { openKeys[f] = it }
            regions.attach(store)
            // filed anew where it was filed under other rules (its places answer as they were filed meanwhile), then its
            // country's national parks once the phone is online, through this store alone: a new region's too
            care.start(store)
        }
        unreadable.value = refused
    }

    /** Lets go of the store open on [f]: its look-after ended, out of the regions searched, closed. */
    private fun detachStore(f: File, regions: Regions) {
        openStores.remove(f)?.let { store ->
            care.stop(store)
            regions.detach(store)
            runCatching { store.close() }
            // what the regions said with it a frame reads no more, till they are asked again ([regionsCounted]); a
            // count made as it went is not kept ([counted]), told once it is detached: a count after it is without it
            storesGone++
            regionsCounted = -1
        }
        openKeys.remove(f)
    }

    /**
     * What Atlas does for each store it attaches ([StoreCare]): the filing anew, then the parks, then the regions'
     * version bumped, so what was built from the store is built again.
     */
    internal val care: StoreCare by lazy {
        StoreCare(
            scope, connectivity.online,
            keepParks = if (config.offline) null else { at, store -> NationalParks(overpass).keep(at, store) },
            changed = { regionVersion.update { it + 1 } },
        )
    }

    /**
     * The country of each published pack, as the list names it: the country of the region whose store holds a point, or
     * of the tiles that serve its windows, before the countries' boxes ([app.atlas.ui.search.HereContext]). The map
     * tells it the list as it reads it; until then the copies Mine and the windows keep say.
     */
    val packCountries: app.atlas.services.PackCountries by lazy {
        app.atlas.services.PackCountries(
            app.atlas.ui.mine.offline.RegionFiles(dirs.regions, dirs.places, dirs.segments),
            listOf(File(dirs.regions, "packs-latest.json"), File(dirs.engine, "windows/index/packs-latest.json")),
        )
    }

    /** The search box: offline over [placeStores]; online it adds Photon and Overpass. */
    val search: SearchEngine by lazy {
        SearchEngine(placeStores, geocoder = if (config.offline) null else geocoder, overpass = if (config.offline) null else overpass)
    }

    /** Nearby places by category (the Map home's row and needs): the place stores, else the map's packs and windows, then online. */
    val places: PlaceFinder by lazy {
        config.placeFinder ?: LayeredPlaceFinder(
            local = { localData },
            overpass = { if (config.offline) null else overpass },
            online = { connectivity.online.value },
            store = { placeStores },
        )
    }

    /** Places handed between screens, by key. */
    val placeCache = PlaceCache()

    fun remember(place: Place): String = placeCache.put(place)

    // ---- Providers -----------------------------------------------------------------------------------------------

    /**
     * What the public Overpass servers did lately, for the map's windows (MapData) and the app's queries alike: a server
     * either found down rests for both, the one either heard from last is asked first, and one with a query under way in
     * the HTTP client's limiter (one at a time on each, for both) after the free ones.
     */
    val overpassServers: OverpassServers by lazy { OverpassServers(inUse = { url -> url.toHttpUrlOrNull()?.let { rootHttp.limiter.busy(it.host) } == true }) }

    val overpass: Overpass by lazy { Overpass(http(Overpass.INFO.id), endpoints = config.overpassEndpoints ?: Overpass.ENDPOINTS, servers = overpassServers) }
    val weather: Weather by lazy { config.weather ?: Weather(http(Weather.ID), dirs.providers, keys, clock = { clock.instant() }) }
    /** Photon for the search box; for an address here, Nominatim too where Photon cannot answer (each unless switched off). */
    val geocoder: Geocoder by lazy { FailoverGeocoder(Photon(http(Photon.INFO.id)), Nominatim(http(Nominatim.INFO.id))) }
    val mangrove: Mangrove by lazy { Mangrove(http(Mangrove.ID)) }

    /** The house numbers OpenStreetMap lacks, read with a region taken offline (unless switched off). */
    val openAddresses: OpenAddresses by lazy { OpenAddresses(http(OpenAddresses.ID)) }

    /** Open ratings for a search's places, from Mangrove's reviews of the area: one request for the whole list. */
    val areaRatings: app.atlas.services.AreaRatings by lazy {
        app.atlas.services.AreaRatings(
            mangrove, clock, online = { !config.offline && connectivity.online.value },
            off = { Mangrove.ID in sourcesOff() }, heldBack = { asked.refused(Mangrove.ID) },
        )
    }

    /** Ratings from Mangrove (open, no key) and the keyed providers the user enabled with a key. */
    val ratings: RatingsAggregator by lazy {
        RatingsAggregator(listOf(mangrove, FoursquareRatings(http(FoursquareRatings.ID), keys), YelpRatings(http(YelpRatings.ID), keys), TripAdvisorRatings(http(TripAdvisorRatings.ID), keys)))
    }

    /**
     * Charger sources: OpenStreetMap through Overpass; Open Charge Map when the user added a key; and the national
     * registers where a search reaches their country (NDW in the Netherlands, the Bundesnetzagentur in Germany), downloaded
     * on Wi-Fi in the background, kept on the phone and refreshed weekly as they are used.
     */
    val chargers: List<ChargerProvider> by lazy {
        val kept = dirs.providers
        val onWifi = { !config.offline && connectivity.online.value && !connectivity.metered.value }
        listOf(
            OsmChargers(overpass), OpenChargeMap(http(OpenChargeMap.ID), keys),
            NdwChargers(http(NdwChargers.ID), kept, maxAge = 7.days, autoDownload = true, mayDownload = onWifi, covers = NdwChargers.COUNTRY, background = scope),
            BnetzaChargers(http(BnetzaChargers.ID), kept, maxAge = 7.days, autoDownload = true, mayDownload = onWifi, covers = BnetzaChargers.COUNTRY, background = scope),
        )
    }

    // ---- Search: saved places, Wikidata, Commons, notes (ui/search) ---------------------------------------------

    private val savedLazy = lazy { app.atlas.ui.search.SavedPlaces.open(File(dirs.files, "saved/saved.db"), clock) }

    /** Saved places and their lists, recent searches, queries kept as layers and hidden brands: on the phone only. */
    val saved: app.atlas.ui.search.SavedPlaces by savedLazy

    /** Wikidata: a place's architect, year, namesake and image, and brand facts. */
    val wikidata: app.atlas.providers.Wikidata by lazy { app.atlas.providers.Wikidata(http(app.atlas.providers.Wikidata.ID)) }

    /** The EU's bathing waters and the Dutch swim register's advisories, for lakes and beaches in the search. */
    val bathing: app.atlas.providers.BathingWaters by lazy { app.atlas.providers.BathingWaters(http(app.atlas.providers.BathingWaters.ID)) }

    /** Wikipedia: a place's article, read in the app. */
    val wikipedia: app.atlas.providers.Wikipedia by lazy { app.atlas.providers.Wikipedia(http(app.atlas.providers.Wikipedia.ID)) }

    /** Wikimedia Commons: images with their licences. */
    val commons: app.atlas.providers.Commons by lazy { app.atlas.providers.Commons(http(app.atlas.providers.Commons.INFO.id)) }

    /** Anonymous OpenStreetMap notes: "leave a note for mappers" and the place quests. */
    val osmNotes: app.atlas.providers.OsmNotes by lazy { app.atlas.providers.OsmNotes(http(app.atlas.providers.OsmNotes.ID)) }

    /** The user's edits to OpenStreetMap, kept on this phone until they are sent (FillIn, the painter). */
    val edits: app.atlas.services.EditQueue by lazy { app.atlas.services.EditQueue.open(dirs.edits) }

    /** Edits sent with the user's own OpenStreetMap account, after their review. */
    val osmEdits: app.atlas.providers.OsmEdits by lazy {
        app.atlas.providers.OsmEdits(http(app.atlas.providers.OsmEdits.ID), createdBy = "Atlas ${BuildConfig.VERSION_NAME}")
    }

    /**
     * The user's OpenStreetMap account: signed in in the browser, the token sealed by the Android Keystore. Switched off
     * while the app has no client id (BuildConfig.OSM_CLIENT_ID, the Gradle property atlas.osmClientId).
     */
    val osmAccount: app.atlas.services.OsmAccount by lazy {
        osmAccountOn(app.atlas.providers.OsmServer.LIVE, BuildConfig.OSM_CLIENT_ID, dirs.osmAccount, "atlas-osm-token")
    }

    /**
     * The test server's round trip (OsmDevCheck) in debug and bench builds that carry its client id
     * (BuildConfig.OSM_DEV_CLIENT_ID, the Gradle property atlas.osmDevClientId): an account of its own on
     * master.apis.dev.openstreetmap.org, so nothing tried there reaches the live map. Null elsewhere.
     */
    val osmDev: app.atlas.services.OsmDevCheck? by lazy {
        val id = BuildConfig.OSM_DEV_CLIENT_ID
        val dev = app.atlas.providers.OsmServer.DEV
        if (!BuildConfig.TIMINGS || id.isBlank()) null
        else app.atlas.services.OsmDevCheck(
            osmAccountOn(dev, id, File(dirs.files, "settings/osm-dev.preferences_pb"), "atlas-osm-dev-token"),
            app.atlas.providers.OsmEdits(http(app.atlas.providers.OsmEdits.ID), dev.api, createdBy = "Atlas ${BuildConfig.VERSION_NAME}"),
        )
    }

    /** An OpenStreetMap account on [server] with client [id] (blank: switched off), kept in [file], sealed by [key]. */
    private fun osmAccountOn(server: app.atlas.providers.OsmServer, id: String, file: File, key: String): app.atlas.services.OsmAccount {
        val redirect = app.atlas.services.OsmAccount.REDIRECT
        return app.atlas.services.OsmAccount(
            PreferenceDataStoreFactory.create(scope = CoroutineScope(scope.coroutineContext + Dispatchers.IO)) { file },
            app.atlas.services.KeystoreSealer(key),
            if (id.isBlank()) null else app.atlas.services.OsmAccount.Osm(app.atlas.providers.OsmAuth(http(app.atlas.providers.OsmEdits.ID), id, redirect, server.web, server.api), redirect),
            scope,
        )
    }

    // ---- Routing -------------------------------------------------------------------------------------------------

    /** BRouter's segment files: what is on the phone and downloads of more. */
    val segments: SegmentStore by lazy { dirs.segments.mkdirs(); SegmentStore(dirs.segments, client = http(app.atlas.ui.mine.SourcesModel.BROUTER.id).client) }

    val brouter: BRouterRouter by lazy {
        dirs.segments.mkdirs()
        val memoryClass = this.context.getSystemService(ActivityManager::class.java)?.memoryClass ?: 64
        // Road limits for trucks and campers, and bridge clearances and depths for boats (the water router uses this router).
        // Asked only while online, and not again where asking cannot change the answer (Overpass switched off, a query
        // refused): the route then comes at once, unchecked, where it waited for nothing.
        val restrictions = if (config.offline) null else OverpassRestrictionSource(
            { ql -> overpass.raw(ql) }, OverpassRestrictionSource.Scope.BOTH,
            mayAsk = { connectivity.online.value },
            retryable = { e -> e !is SwitchedOffException && e !is OverpassException },
        )
        // Street names for the instructions come from the map's packs, else Overpass (BRouter's data has none).
        BRouterRouter(dirs.segments, dirs.profiles, memoryClassMb = memoryClass, restrictions = restrictions, namer = localData.wayNamer())
    }

    /** Charging stops for the EV planner, from every charger source that is ready and not switched off, merged. */
    val chargerSource: ChargerSource by lazy {
        ChargerSource { corridor, minKw, connectors ->
            // one switched off is held back, and counted so where asking it now would have sent a request: online, and for
            // a register only where the corridor reaches its country and a download is due (ChargerProvider.wouldSendAlong)
            val online = !config.offline && connectivity.online.value
            val ready = chargers.filter { p ->
                p.state() == ProviderState.READY && !heldBack(p.id) { online && p.wouldSendAlong(corridor.line, corridor.bufferMetres) }
            }
            // each source by its deadline, and none failing the plan: one source's bad answer (a parse error) failed it
            val found = ChargerMerge.gather(ready, CHARGERS_ALONG_DEADLINE) { p ->
                p.along(corridor.line, corridor.bufferMetres, ChargerFilters(minKw = minKw, connectors = connectors))
            }
            ChargerMerge.merge(found)
        }
    }

    /** Every mode: land through BRouter, water through Atlas's water router, electric vehicles through the EV planner. */
    val router: Router by lazy { config.router ?: MultiRouter.standard(brouter, WaterRouter(brouter), EvPlanner(brouter, chargerSource)) }

    // ---- The phone -----------------------------------------------------------------------------------------------

    val location: SwitchableLocation by lazy {
        SwitchableLocation(config.demoLocation?.let(::demoAt) ?: AndroidLocationSource(this.context, scope), scope)
    }

    /** Puts the app at a fixed demo location (CI, screenshots). */
    fun useDemoLocation(at: LatLon) = location.use(demoAt(at))

    /** A demo position whose fixes carry the app's time, so a fixed test clock and the fixes agree. */
    private fun demoAt(at: LatLon) = DemoLocationSource(at, clock = { clock.instant() })

    /** The voice of the guide: the phone's TextToSpeech, earcons and vibrations (the go package's [app.atlas.ui.go.TtsVoice]). */
    val voice: Voice by lazy { app.atlas.ui.go.TtsVoice.forApp(this.context) }

    /** Routes and guidance: the trip being guided, Ears only, and what the Go tab keeps (the go package). */
    val go: app.atlas.ui.go.GoHub by lazy { app.atlas.ui.go.GoHub(this) }

    /** The mine package's long-lived part: offline regions, where you have been, the barometer's log, the voice settings. */
    val mine: app.atlas.ui.mine.MineHub by lazy { app.atlas.ui.mine.MineHub(this) }

    /** The local package's long-lived part: the space station's orbit and passes, the zoom ladder's pictures, the waste calendar. */
    val local: app.atlas.ui.local.LocalHub by lazy { app.atlas.ui.local.LocalHub(this) }

    /** The offline regions: map, places, routing and voice layers, downloaded in the background (the mine package). */
    val regions: RegionManager by lazy { mine.offline }

    // ---- The map's engine ----------------------------------------------------------------------------------------

    private val mapDataLazy = lazy { app.atlas.services.MapData(this) }

    /** The map's region packs and the live moment's forecast, wired to every map (the 1:1 engine draws from them). */
    val mapData: app.atlas.services.MapData by mapDataLazy

    // ---- Features on Atlas's own data ----------------------------------------------------------------------------

    private val localDataLazy = lazy {
        val shelf = app.atlas.services.PackShelf({ mapData.packs.local().map { it.file } })
        // what's here where nothing on the phone holds the point: the map's window data, kept, else from Atlas's packs
        val windows = app.atlas.services.HereWindows(
            kept = { x, y -> app.atlas.mapview.MapEngine.windowsDir()?.let { File(it, "${app.atlas.tiles.WindowPacks.LEVEL}-$x-$y.json.gz") } },
            packed = { x, y -> if (config.offline || !connectivity.online.value) null else mapData.packedWindow(x, y) },
        )
        // every other lookup's places where nothing on the phone holds them: the same windows' data, kept or from the packs
        val windowPlaces = app.atlas.services.WindowPlaces(
            dir = { app.atlas.mapview.MapEngine.windowsDir() },
            packed = { x, y -> if (config.offline || !connectivity.online.value) throw java.io.IOException("offline") else mapData.packedWindow(x, y) },
        )
        app.atlas.services.LocalData(
            stores = { placeStores },
            packs = shelf,
            countryAt = { at -> app.atlas.ui.search.HereContext.country(this, at) },
            overpass = { if (config.offline) null else overpass },
            isOnline = { !config.offline && connectivity.online.value },
            onClose = shelf::close,
            windows = { at, radiusM -> windows.around(at, radiusM, HERE_WINDOW_MS) },
            windowPlaces = windowPlaces,
        )
    }

    /**
     * The features' data, offline first: the downloaded regions' place stores, the map's own packs (the bundled
     * Westerkerk, the renders', city, country and Overpass-built ones), then Overpass online where nothing covers.
     */
    val localData: app.atlas.services.LocalData by localDataLazy

    /** CI's demo (`atlas.ci`) and the bench shortcut (`atlas.bench`): the home opens on the Westerkerk. */
    @Volatile
    var ciDemo: Boolean = false

    /**
     * CI's run (`atlas.ci`): the phone builds no windows, so the emulator asks no server for them; its map is the canal
     * ring CI puts on the device (MainActivity.BENCH_PACKS), as no APK carries a map.
     */
    @Volatile
    var ciRun: Boolean = false

    /**
     * Whether this process fetches the world beyond the countries (ENGINE.md step 5: world.idx and the globe at the first
     * start, a block's parts as a view enters it): completed by the first launch of the map, except in CI's runs
     * (`atlas.ci`), which ask no server for the world as they ask none for windows, but for CI's world phase
     * (`atlas.ci.world`, ci/smoke.sh). A process that opens no map (CI's screen list, VK facts and bench) fetches none.
     */
    val worldFetch = kotlinx.coroutines.CompletableDeferred<Unit>()

    /**
     * CI's light (`atlas.ci.theme`): the home's map in this theme whatever the settings say, so two launches compared
     * pixel for pixel draw the same moment instead of whichever the live forecast gave each by then.
     */
    @Volatile
    var ciTheme: app.atlas.mapview.Theme? = null

    /**
     * CI's glass (`atlas.ci.glass`): the Map home's chrome and the bottom bar frosted whatever the settings say, so CI's
     * pill check still judges the core's glass under them (ci/smoke.sh).
     */
    @Volatile
    var ciGlass: Boolean = false

    /** Whether the Map home's chrome and the bottom bar are frosted glass ([SettingsKeys.FROSTED_GLASS], CI's [ciGlass]). */
    val frostedGlass: Flow<Boolean> by lazy { settings.flow(SettingsKeys.FROSTED_GLASS, false).map { it || ciGlass } }

    init {
        if (config.mapEngine) mapData.wire()
    }

    override fun close() {
        scope.cancel()
        synchronized(openStores) { openStores.values.forEach { runCatching { it.close() } } }
        if (savedLazy.isInitialized()) runCatching { saved.close() }
        if (localDataLazy.isInitialized()) runCatching { localData.close() }
    }

    companion object {
        /**
         * Whether a store's file was replaced by another at its path: its identity when opened ([recorded]) and now
         * ([now]) both known and not the same. A key that cannot be read (the system says none, or the file went
         * between the listing and the look) is not another file.
         */
        fun replacedFile(recorded: Any?, now: Any?): Boolean = recorded != null && now != null && recorded != now

        /** The Westerkerk, Amsterdam: the CI demo location and the first view before any fix. */
        val WESTERKERK = LatLon(52.37452, 4.88377)

        /** The longest the EV planner waits for one charger source along a route: the others' chargers plan without it. */
        val CHARGERS_ALONG_DEADLINE = 90.seconds

        /** What's here: the longest a window's data from Atlas's packs is waited on (its index first, once), ms. */
        const val HERE_WINDOW_MS = 15_000L
    }
}
