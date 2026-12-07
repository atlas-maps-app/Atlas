package app.atlas

import android.content.Intent
import android.content.pm.ShortcutInfo
import android.content.pm.ShortcutManager
import android.graphics.drawable.Icon
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.core.splashscreen.SplashScreen.Companion.installSplashScreen
import app.atlas.mapcore.CoreConfig
import app.atlas.mapcore.MapCore
import app.atlas.mapview.vk.VkBench
import app.atlas.mapview.vk.VkBenchScreen
import app.atlas.mapview.vk.VkFactsScreen
import app.atlas.nav.AtlasRoot
import app.atlas.nav.BackStackNavigator
import app.atlas.nav.CiScreens
import app.atlas.nav.Dest
import app.atlas.nav.Links
import app.atlas.services.SettingsKeys
import java.io.File
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch

/**
 * The one activity: edge to edge, a splash screen until the saved map view is read, the app's navigation, and the ways
 * in: `geo:` links, openstreetmap.org links, shared text, and CI's `atlas.screen` / `atlas.ci` extras. A link opens the
 * app on its screen over the map at its point; while the app runs, it lands on top of the screens open.
 */
class MainActivity : ComponentActivity() {
    internal var navigator: BackStackNavigator? = null
        private set

    override fun onCreate(savedInstanceState: Bundle?) {
        // The core's first-frame line counts from here (`vk first frame`, plan-vector §3).
        if (app.atlas.mapview.MapEngine.startedAt == 0L) app.atlas.mapview.MapEngine.startedAt = android.os.SystemClock.uptimeMillis()
        val splash = installSplashScreen()
        super.onCreate(savedInstanceState)
        val services = services
        val intent = launchIntent(intent).also { setIntent(it) }

        // CI: list the screens it can open, and leave.
        if (intent.getStringExtra(EXTRA_SCREEN) == SCREEN_LIST) {
            writeScreenList()
            finish()
            return
        }
        // Debug and bench builds: the map lists the render packs CI puts on its emulator (the canal ring its runs draw at
        // the Westerkerk home), as no APK carries a map
        if (BuildConfig.TIMINGS) app.atlas.mapview.MapEngine.benchPacks = ::benchPacks
        if (intent.getBooleanExtra(EXTRA_CI, false)) {
            services.ciDemo = true
            services.ciRun = true
            services.useDemoLocation(Services.WESTERKERK)
        }
        intent.getStringExtra(EXTRA_CI_THEME)?.let { t -> services.ciTheme = app.atlas.mapview.Theme.entries.firstOrNull { it.name == t } }
        if (intent.getBooleanExtra(EXTRA_CI_GLASS, false)) services.ciGlass = true
        // The bench shortcut: CI's home frame (the Westerkerk) on the phone, with the phone's own location and the windows
        // the phone takes from the Netherlands' tiles
        if (intent.getBooleanExtra(EXTRA_BENCH, false)) services.ciDemo = true
        // CI's debug screen: what the phone's OpenGL ES offers (logcat gets it too)
        if (intent.getStringExtra(EXTRA_SCREEN) == SCREEN_GLCAPS) {
            setContent { app.atlas.mapview.GlCapsScreen() }
            return
        }
        benchFetches(services, intent)
        // VK facts and VK bench (plan-vector A0): the phone's Vulkan, and the stand-in measured on it
        if (showVulkanScreen(intent)) return
        offerBenchShortcuts()
        // The world beyond the countries comes with the map (not with CI's other screens, nor VK facts and bench)
        allowWorld(services, intent)
        // The map's core starts with the first map screen, on its own thread beside Compose's first frame (T8), behind
        // the crash guard; it draws the maps where it has tiles, today's map elsewhere (the transitional rule until A5),
        // and a phone that cannot run it shows T2's honest state in the map's place.
        startCore(this, intent)
        // back from signing in to OpenStreetMap after Android stopped the app meanwhile: on the account's screen, as left
        val signingIn = finishOsmSignIn(intent)
        if (!signingIn) resumeOsmEdits()
        app.atlas.mapview.MapEngine.online = { services.connectivity.online.value && !services.config.offline }

        val camera = services.startCamera
        splash.setKeepOnScreenCondition { !camera.isCompleted }
        enableEdgeToEdge()
        val start = if (savedInstanceState != null) null else if (signingIn) listOf(Dest.Home(), Dest.OsmAccount) else stackFor(intent)
        // The welcome (the Welcome board) once, over the map, on the first plain launch: not over a link, CI or a sign-in.
        // Shown is seen, however it is left (back, or the app closed on it); Mine's Tour shows it again
        val welcome = savedInstanceState == null && start == null && !services.ciDemo
        setContent {
            val nav = rememberSaveable(saver = BackStackNavigator.Saver) { BackStackNavigator(start ?: listOf(Dest.Home())) }
            SideEffect { navigator = nav }
            if (welcome) LaunchedEffect(nav) {
                if (services.settings.flow(SettingsKeys.ONBOARDED, false).first()) return@LaunchedEffect
                nav.go(Dest.Onboarding())
                services.settings.set(SettingsKeys.ONBOARDED, true)
            }
            AtlasRoot(services, nav)
        }
    }

    override fun onNewIntent(sent: Intent) {
        super.onNewIntent(sent)
        val intent = launchIntent(sent)
        setIntent(intent)
        // Already running: write the list, and stay where the user is.
        if (intent.getStringExtra(EXTRA_SCREEN) == SCREEN_LIST) {
            writeScreenList()
            return
        }
        if (intent.getBooleanExtra(EXTRA_CI, false)) {
            services.ciDemo = true
            services.ciRun = true
            services.useDemoLocation(Services.WESTERKERK)
        }
        intent.getStringExtra(EXTRA_CI_THEME)?.let { t -> services.ciTheme = app.atlas.mapview.Theme.entries.firstOrNull { it.name == t } }
        if (intent.getBooleanExtra(EXTRA_CI_GLASS, false)) services.ciGlass = true
        if (intent.getBooleanExtra(EXTRA_BENCH, false)) services.ciDemo = true
        // CI's debug screen: what the phone's OpenGL ES offers (logcat gets it too)
        if (intent.getStringExtra(EXTRA_SCREEN) == SCREEN_GLCAPS) {
            setContent { app.atlas.mapview.GlCapsScreen() }
            return
        }
        benchFetches(services, intent)
        if (showVulkanScreen(intent)) return
        allowWorld(services, intent)
        if (finishOsmSignIn(intent)) return
        // CI's screens replace the stack; a link lands on top of where the user is, and back returns there
        val stack = stackFor(intent) ?: return
        if (intent.getStringExtra(EXTRA_SCREEN) != null) navigator?.reset(stack) else navigator?.land(stack)
    }

    /**
     * The browser's redirect back from signing in to OpenStreetMap ([app.atlas.services.OsmAccount.REDIRECT]): its code is
     * exchanged for the token off the main thread, by the account whose sign-in it answers (the user's, or the test
     * server's round trip), and the user stays where they were. Signed in, the edits that waited for it go. True when the
     * intent was one.
     */
    private fun finishOsmSignIn(intent: Intent): Boolean {
        val uri = intent.dataString ?: return false
        if (intent.action != Intent.ACTION_VIEW || !uri.startsWith(app.atlas.services.OsmAccount.REDIRECT)) return false
        val services = services
        val context = applicationContext
        services.scope.launch(kotlinx.coroutines.Dispatchers.IO) {
            val dev = services.osmDev?.account
            val account = if (dev != null && dev.awaits(uri)) dev else services.osmAccount
            if (!account.finish(uri)) {
                android.util.Log.w("Atlas", "OpenStreetMap sign-in did not finish: ${account.failure.value}")
            } else if (account === services.osmAccount) {
                app.atlas.services.EditSender.schedule(context)
            }
        }
        return true
    }

    /** Edits that wait while the user is signed in (the app stopped before their send was asked for) go now. */
    private fun resumeOsmEdits() {
        val services = services
        val context = applicationContext
        services.scope.launch(kotlinx.coroutines.Dispatchers.IO) {
            if (services.edits.pending.isNotEmpty() && services.osmAccount.token() != null) app.atlas.services.EditSender.schedule(context)
        }
    }

    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        // The pipeline cache goes back to disk when the app leaves the screen or memory is short (D5.6).
        MapCore.sharedOrNull()?.trimMemory(level)
    }

    /**
     * VK bench's real map on a phone fetches the windows and the world as the app's map does (the map start's own two
     * statements, run before the bench's screen shows): the bench opened by its shortcut, its length chosen on the
     * screen. Not a launch that names its length (CI's runs: `ci`, the crash guard's, `pills`), which draws the canal
     * ring CI puts on the device and fetches nothing.
     */
    private fun benchFetches(services: Services, intent: Intent) {
        if (intent.getStringExtra(EXTRA_SCREEN) != SCREEN_VKBENCH || intent.hasExtra(EXTRA_VK_BENCH) || intent.getBooleanExtra(EXTRA_VK_CI, false)) return
        allowWorld(services, intent)
        app.atlas.mapview.MapEngine.online = { services.connectivity.online.value && !services.config.offline }
    }

    /** VK facts or VK bench, when the intent asks for one; true when shown. */
    private fun showVulkanScreen(intent: Intent): Boolean {
        val screen = intent.getStringExtra(EXTRA_SCREEN)
        if (screen != SCREEN_VKFACTS && screen != SCREEN_VKBENCH) return false
        val config = coreConfig(this, intent)
        if (screen == SCREEN_VKFACTS) {
            // The crash guard's reset only in the debug and bench builds (D5.10: the owner's retry by hand).
            setContent { VkFactsScreen(config, guardReset = BuildConfig.TIMINGS) }
        } else {
            val length = when (intent.getStringExtra(EXTRA_VK_BENCH)) {
                "full" -> VkBench.Length.FULL
                "quick" -> VkBench.Length.QUICK
                "ci" -> VkBench.Length.CI
                "pills" -> VkBench.Length.PILLS
                else -> null // the owner picks Quick, Full or Pills on the screen
            }
            setContent { VkBenchScreen(config, length) }
        }
        return true
    }

    private fun writeScreenList() = File(filesDir, CI_SCREENS_FILE).writeText(screenList())

    /**
     * Debug and bench builds ([BuildConfig.TIMINGS]): launcher shortcuts (a long press on the icon), so a phone is read
     * without adb: CI's home frame (the Westerkerk with each frame's timings), VK facts, VK bench, and the GL facts.
     * Each starts a fresh task, so the home's camera is the demo's even when the app was open elsewhere. Their labels are
     * for the developer only (release builds have none), hence not translated.
     */
    private fun offerBenchShortcuts() {
        if (!BuildConfig.TIMINGS) return
        val app = applicationContext
        Thread({
            runCatching {
                val shortcuts = app.getSystemService(ShortcutManager::class.java) ?: return@runCatching
                if (shortcuts.dynamicShortcuts.map { it.id }.toSet() == setOf(SHORTCUT_TIMINGS, SHORTCUT_VKFACTS, SHORTCUT_VKBENCH, SHORTCUT_GLCAPS)) {
                    return@runCatching
                }
                fun open(screen: String, bench: Boolean) = Intent(Intent.ACTION_MAIN)
                    .setClass(app, MainActivity::class.java)
                    .putExtra(EXTRA_SCREEN, screen)
                    .putExtra(EXTRA_BENCH, bench)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK)
                val icon = Icon.createWithResource(app, R.mipmap.ic_launcher)
                shortcuts.setDynamicShortcuts(
                    listOf(
                        ShortcutInfo.Builder(app, SHORTCUT_TIMINGS).setShortLabel("Timings").setLongLabel("Westerkerk timings")
                            .setIcon(icon).setIntent(open("home", bench = true)).setRank(0).build(),
                        ShortcutInfo.Builder(app, SHORTCUT_VKFACTS).setShortLabel("VK facts").setLongLabel("Device and Vulkan facts")
                            .setIcon(icon).setIntent(open(SCREEN_VKFACTS, bench = false)).setRank(1).build(),
                        ShortcutInfo.Builder(app, SHORTCUT_VKBENCH).setShortLabel("VK bench").setLongLabel("Vulkan bench")
                            .setIcon(icon).setIntent(open(SCREEN_VKBENCH, bench = false)).setRank(2).build(),
                        ShortcutInfo.Builder(app, SHORTCUT_GLCAPS).setShortLabel("GL facts").setLongLabel("Device and GL facts")
                            .setIcon(icon).setIntent(open(SCREEN_GLCAPS, bench = false)).setRank(3).build(),
                    ),
                )
            }
        }, "atlas-shortcuts").apply { isDaemon = true }.start()
    }

    companion object {
        /** CI: the screen to open, by its name in [CiScreens] (or a route); "list" writes the names and finishes. */
        const val EXTRA_SCREEN = "atlas.screen"

        /** CI: true puts the app at the demo location (the Westerkerk) instead of the phone's GPS. */
        const val EXTRA_CI = "atlas.ci"

        /** CI: the home's map in this theme (a [app.atlas.mapview.Theme] name, `DAY`), whatever the live forecast says. */
        const val EXTRA_CI_THEME = "atlas.ci.theme"

        /** CI: true frosts the Map home's chrome and the bottom bar whatever the settings say (CI's pill check). */
        const val EXTRA_CI_GLASS = "atlas.ci.glass"

        /** CI: true fetches the world in a CI run (`atlas.ci`), which otherwise asks no server for it (smoke.sh's world phase). */
        const val EXTRA_CI_WORLD = "atlas.ci.world"

        /**
         * The world's fetch, once a launch of the map says whether it may (Services.worldFetch): not in CI's runs, but for
         * its world phase.
         */
        private fun allowWorld(services: Services, intent: Intent) {
            if (!services.ciRun || intent.getBooleanExtra(EXTRA_CI_WORLD, false)) services.worldFetch.complete(Unit)
        }
        const val SCREEN_LIST = "list"

        /** CI: the device facts and the OpenGL ES capabilities (not in [screenList]: the bench run opens it by name). */
        const val SCREEN_GLCAPS = "glcaps"

        /** VK facts (plan-vector A0): the phone's Vulkan as the core reads it, with Copy (not in [screenList]). */
        const val SCREEN_VKFACTS = "vkfacts"

        /** VK bench (plan-vector A0): the stand-in measured on the phone's Vulkan (not in [screenList]). */
        const val SCREEN_VKBENCH = "vkbench"

        /** VK bench's length: "quick", "full" or "ci" (absent: the owner chooses on the screen). */
        const val EXTRA_VK_BENCH = "atlas.vk.bench"

        /**
         * Debug and bench builds: where the crash guard aborts on purpose (CoreConfig names them all): a stage as it
         * begins (instance, facts, device, cache, surface, frames, profiles, close); `pipelines` and `colour` at their
         * first pipeline, `pipelines:<name>` and `colour:<name>` at that pipeline or shader module
         * (`pipelines:composite`); `<stage>:release[:<kind>]` as the stage's first thing (of that kind) goes, in VK
         * bench's 10-bit colour stage a 10-bit one (`colour:release:frame`, `colour:release:swapchain`).
         */
        const val EXTRA_VK_PLANT = "atlas.vk.plant"

        /** Debug builds: the Khronos validation layer packaged in the APK, on. */
        const val EXTRA_VK_VALIDATION = "atlas.vk.validation"

        /** CI: a `vk frame` line per frame. */
        const val EXTRA_VK_CI = "atlas.vk.ci"
        private const val SHORTCUT_VKFACTS = "bench-vkfacts"
        private const val SHORTCUT_VKBENCH = "bench-vkbench"

        /** The core's options for this launch: the planted stage, validation and CI's log only in debug and bench builds. */
        fun coreConfig(context: android.content.Context, intent: Intent): CoreConfig = CoreConfig.of(
            context,
            plant = if (BuildConfig.TIMINGS) intent.getStringExtra(EXTRA_VK_PLANT).orEmpty() else "",
            validation = BuildConfig.TIMINGS && intent.getBooleanExtra(EXTRA_VK_VALIDATION, false),
            ciLog = BuildConfig.TIMINGS && intent.getBooleanExtra(EXTRA_VK_CI, false),
        )

        /**
         * Debug and bench builds: the map as a phone without usable Vulkan shows it, T2's honest state (plan-vector K11);
         * `--ez atlas.vk.off true`.
         */
        const val EXTRA_VK_OFF = "atlas.vk.off"

        /** Debug and bench builds: `texture` draws the map's core into a TextureView (HWUI frosts the pills, K11b). */
        const val EXTRA_VK_HOST = "atlas.vk.host"

        /** Debug and bench builds: a scripted run of the home's map for CI (`transition`: K11's switch and back). */
        const val EXTRA_VK_SCRIPT = "atlas.vk.script"

        /**
         * Starts the process's core on a thread of its own (once), through the maps' engine, which draws the maps with
         * it from then on ([app.atlas.mapview.MapEngine.startCore]); the debug switches above apply in debug and bench
         * builds.
         */
        fun startCore(context: android.content.Context, intent: Intent) {
            val config = coreConfig(context.applicationContext, intent)
            val engine = app.atlas.mapview.MapEngine
            if (BuildConfig.TIMINGS) {
                if (intent.getStringExtra(EXTRA_VK_HOST) == "texture") engine.host = app.atlas.mapview.vk.VkHost.TEXTURE
                intent.getStringExtra(EXTRA_VK_SCRIPT)?.let { engine.script = it }
            }
            val off = if (BuildConfig.TIMINGS && intent.getBooleanExtra(EXTRA_VK_OFF, false)) "the debug switch atlas.vk.off is on" else null
            engine.startCore(config, off, context.applicationContext.assets)
            if (off == null) engine.warmPacks()
        }

        /** The bench shortcut: true opens the home on CI's demo camera (the Westerkerk) but keeps the phone's location. */
        const val EXTRA_BENCH = "atlas.bench"

        /**
         * Debug and bench builds: where CI puts render packs for the map to list beside the windows (ci/smoke.sh pushes
         * the canal ring there, :app:benchTiles, which CI's runs draw at the Westerkerk home: no APK carries a map, and
         * CI's run builds no windows). Outside the app's data, so neither a reinstall nor `pm clear` empties it; a phone
         * has none.
         */
        const val BENCH_PACKS = "/data/local/tmp/atlas"

        /** The render packs in [BENCH_PACKS], by name; none where there is no such folder. */
        fun benchPacks(): List<File> =
            File(BENCH_PACKS).listFiles { f -> f.isFile && f.name.endsWith(".atlas") }.orEmpty().sortedBy { it.name }
        private const val SHORTCUT_TIMINGS = "bench-timings"
        private const val SHORTCUT_GLCAPS = "bench-glcaps"
        const val CI_SCREENS_FILE = "ci_screens.txt"

        /** Every screen CI opens: the app's ([CiScreens]). */
        fun screenList(): String = CiScreens.list()

        /** Every extra above: CI's, the bench's and the core's debug switches, which only debug and bench builds read. */
        private val DEBUG_EXTRAS = listOf(
            EXTRA_SCREEN, EXTRA_CI, EXTRA_CI_THEME, EXTRA_CI_GLASS, EXTRA_CI_WORLD, EXTRA_BENCH, EXTRA_VK_BENCH,
            EXTRA_VK_PLANT, EXTRA_VK_VALIDATION, EXTRA_VK_CI, EXTRA_VK_OFF, EXTRA_VK_HOST, EXTRA_VK_SCRIPT,
        )

        /** Whether this build reads [DEBUG_EXTRAS]: [BuildConfig.TIMINGS], debug and bench builds; a test sets it either way. */
        internal var timings: Boolean = BuildConfig.TIMINGS

        /**
         * The intent as this build reads it, at launch and while running alike: a release build drops [DEBUG_EXTRAS], so
         * another app's intent can neither open CI's screens, VK bench or the demo location nor flip the core's switches;
         * its link, shared text, action and type stay. Debug and bench builds read it whole (CI's runs, the shortcuts).
         */
        fun launchIntent(intent: Intent, timings: Boolean = this.timings): Intent {
            if (timings || DEBUG_EXTRAS.none { intent.hasExtra(it) }) return intent
            return Intent(intent).apply { DEBUG_EXTRAS.forEach { removeExtra(it) } }
        }

        /** The back stack an intent asks for, or null to keep what is there. */
        fun stackFor(intent: Intent): List<Dest>? {
            intent.getStringExtra(EXTRA_SCREEN)?.let { name -> return CiScreens.stackFor(name) }
            return when (intent.action) {
                Intent.ACTION_VIEW -> intent.dataString?.let { Links.forUri(it) }
                Intent.ACTION_SEND -> intent.getStringExtra(Intent.EXTRA_TEXT)?.let { Links.forText(it) }
                else -> null
            }
        }
    }
}
