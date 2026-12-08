import java.io.File
import java.util.Properties
import javax.inject.Inject

// :transit, public transport: the planner in the APK. The planner is Rust (planner/, behind the C interface of
// abi/); jni/ puts it behind JNI in a library of its own, libatlastransit.so, for arm64-v8a and x86_64, built by
// CMake with the NDK that mapcore/tools.properties pins (CMake runs cargo: jni/CMakeLists.txt); the Kotlin façade
// (src/main/kotlin, pure Kotlin: no Android types) is what an app calls. README.md says what the planner does;
// abi/include/atlas_transit.h what crosses.
//
// The module's tests run on the JVM against a host build of the same library (transitHost: jni/'s CMake project for
// this machine, into libatlastransit_host), found through -Datlas.transit.host. They read the planner's own test
// timetables (planner/tests/data), the C program's expected words (abi/tests/host.expected) and the header.
// -Datlas.transit.file=<a country's timetable> lets TimingTest time the façade on it; without it that test is
// skipped. The host compiler is ATLAS_HOST_CXX with ATLAS_HOST_CXXFLAGS and ATLAS_HOST_LDFLAGS when set (CI), else
// CXX and the rest, else the system's; CMake and Ninja are the Android SDK's at the pinned version unless
// -Patlas.cmake (or ATLAS_CMAKE) names another.
plugins {
    alias(libs.plugins.android.library)
}

val pins = Properties().apply {
    load(providers.fileContents(rootProject.layout.projectDirectory.file("mapcore/tools.properties")).asText.get().reader())
}
fun pin(key: String): String = pins.getProperty(key) ?: error("mapcore/tools.properties has no $key")

android {
    namespace = "app.atlas.transit"
    compileSdk = 37
    ndkVersion = pin("ndk.version")

    defaultConfig {
        minSdk = 29
        externalNativeBuild {
            cmake {
                targets += "atlastransit"
                // no C++ library: the JNI file is C++ as C, and the library asks for the C library alone
                arguments += "-DANDROID_STL=none"
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("jni/CMakeLists.txt")
            version = pin("cmake.version")
            // inside the build folder (build-builders/<name>/transit/cxx for a builder), not transit/.cxx
            buildStagingDirectory = layout.buildDirectory.dir("cxx").get().asFile
        }
    }

    // The ABIs and build types are :mapcore's, so an app that takes both finds each for every variant. The Rust is
    // cargo's release build in all three (abi/Cargo.toml: for size, LTO, a panic aborts); the JNI file is CMake's.
    buildTypes {
        debug {
            ndk { abiFilters += listOf("arm64-v8a", "x86_64") }
        }
        release {
            ndk { abiFilters += "arm64-v8a" }
        }
        create("bench") {
            initWith(getByName("release"))
            ndk { abiFilters.clear(); abiFilters += listOf("arm64-v8a", "x86_64") }
            matchingFallbacks += "release"
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

// What the linked library asks of the phone and gives the linker is judged as it is linked (jni/CMakeLists.txt runs
// jni/Linked.cmake after every link), and the judgment leaves its word beside the build: linked.txt. Each native
// build is asked for that word here, so a link nobody judged fails the build as a refused one does: no word, or one
// older than the library. (Found by the folders AGP builds into, <build>/cxx/<type>/<hash>/<ABI> and
// <build>/intermediates/cxx/<type>/<hash>/obj/<ABI>: where no library is found there, that fails too, so the
// question cannot go unasked. A library the judgment refuses is put aside as it is refused, so none without its
// word stays behind in a folder of an older configuration.)
val linkedWords = layout.buildDirectory.dir("cxx")
val linkedLibraries = layout.buildDirectory.dir("intermediates/cxx")
val nativeBuilds = "buildCMake" // (AGP's name for a native build: buildCMake<CMake's build type>[<ABI>][<target>])
tasks.matching { it.name.startsWith(nativeBuilds) }.configureEach {
    val words = linkedWords
    val libraries = linkedLibraries
    doLast {
        val (type, abi) = Regex("^buildCMake(\\w+)\\[([^\\]]+)]").find(name)?.destructured
            ?: error("$name: not a native build's name as this build file knows them (buildCMake<type>[<ABI>]…)")
        val built = libraries.get().asFile.resolve(type).listFiles().orEmpty()
            .map { it.name to it.resolve("obj/$abi/libatlastransit.so") }.filter { it.second.isFile }
        check(built.isNotEmpty()) {
            "$name: no libatlastransit.so under ${libraries.get().asFile}/$type/*/obj/$abi, so what it links to cannot be asked for"
        }
        for ((hash, library) in built) {
            val word = words.get().asFile.resolve("$type/$hash/$abi/linked.txt")
            check(word.isFile && word.lastModified() >= library.lastModified()) {
                "$library was linked and not judged (jni/Linked.cmake, which jni/CMakeLists.txt runs after every link): " +
                    if (word.isFile) "$word is older than the library" else "there is no $word"
            }
        }
    }
}

// That question hangs on the tasks' names, which are AGP's: a native build named otherwise would be asked nothing,
// and nothing would be red. So the names are asked for too, once every project is evaluated and whatever the build
// was asked to do: a debug build's and a release build's (bench is built as release is) for each ABI. Where one is
// missing the build fails here and says which.
//
// A build asked for a device's ABIs alone is asked for less. Android Studio's Run on a phone or an emulator passes
// them (-Pandroid.injected.build.abi, the device's own first), and AGP then makes no native build for an ABI the
// device has not, and a debug build for the first of them alone (asked for x86_64 and arm64-v8a, AGP 9.4
// makes the debug build for x86_64 and the release build for both). Such a build is asked for the two names of the
// first of those ABIs, where that is one of this module's, and for none where it is another: which builds AGP
// makes then is its to say, and a build it configured as it was asked to must not fail here. So under such a
// build the native builds of an ABI after the first go unseen where they are named otherwise. They are seen by
// every build asked for no ABI, as CI's and the fleet's all are.
gradle.projectsEvaluated {
    val names = tasks.names
    val asked = providers.gradleProperty("android.injected.build.abi").orNull?.split(',')?.map { it.trim() }
    val abis = listOf("arm64-v8a", "x86_64").filter { asked == null || it == asked.first() }
    val missing = listOf("Debug", "RelWithDebInfo").flatMap { type -> abis.map { "$nativeBuilds$type[$it]" } }
        .filter { expected -> names.none { it.startsWith(expected) } }
    if (missing.isNotEmpty()) {
        throw GradleException(
            "transit/build.gradle.kts asks each native build for the link's word by the build's task, found by its name, " +
                "and no task of this project is named ${missing.joinToString()}: those builds would be linked and asked nothing. " +
                "Its tasks with CMake in their names: ${names.filter { "CMake" in it }.ifEmpty { listOf("none") }.joinToString()}" +
                (asked?.let { " (the build was asked for the ABIs ${it.joinToString()} alone)" } ?: "")
        )
    }
}

val osName: String = providers.systemProperty("os.name").get().lowercase()
val isMac = osName.contains("mac")
val home: String = providers.systemProperty("user.home").get()

/** The Android SDK: ANDROID_HOME, ANDROID_SDK_ROOT, or where Android Studio puts it. */
val sdkDir: File? = listOfNotNull(
    providers.environmentVariable("ANDROID_HOME").orNull,
    providers.environmentVariable("ANDROID_SDK_ROOT").orNull,
    if (isMac) "$home/Library/Android/sdk" else "$home/Android/Sdk",
).map(::File).firstOrNull { it.isDirectory }

val sdkCmakeBin: File? = sdkDir?.resolve("cmake/${pin("cmake.version")}/bin")?.takeIf { it.resolve("cmake").isFile }
val cmakeExe: String = providers.gradleProperty("atlas.cmake").orElse(providers.environmentVariable("ATLAS_CMAKE"))
    .getOrElse(sdkCmakeBin?.resolve("cmake")?.path ?: "cmake")
val ninjaExe: String? = providers.gradleProperty("atlas.ninja").orElse(providers.environmentVariable("ATLAS_NINJA")).orNull
    ?: sdkCmakeBin?.resolve("ninja")?.takeIf { it.isFile }?.path

/** The JDK the tests run on: its jni.h for the host build. */
val testJdk: Provider<String> = javaToolchains.launcherFor { languageVersion.set(JavaLanguageVersion.of(17)) }
    .map { it.metadata.installationPath.asFile.absolutePath }

/** The host compiler's environment: CI's ATLAS_HOST_* (as :mapcorecheck's host build takes them), else CXX and the rest. */
val compilerEnvironment: Map<String, String> = listOf("CXX", "CXXFLAGS", "LDFLAGS").mapNotNull { k ->
    (providers.environmentVariable("ATLAS_HOST_$k").orNull ?: providers.environmentVariable(k).orNull)?.let { k to it }
}.toMap()

/**
 * Configures jni/'s CMake project for this machine (again when its command or environment changes) and builds
 * libatlastransit_host. CMake, Ninja and cargo keep their own incremental state, so a build after no change is quick.
 */
@DisableCachingByDefault(because = "CMake, Ninja and cargo keep their own incremental state")
abstract class TransitHostBuild @Inject constructor(private val exec: ExecOperations) : DefaultTask() {
    @get:InputFiles
    @get:PathSensitive(PathSensitivity.RELATIVE)
    @get:IgnoreEmptyDirectories
    abstract val sources: ConfigurableFileCollection

    @get:Internal abstract val sourceDir: DirectoryProperty
    @get:Internal abstract val cmakeDir: DirectoryProperty
    @get:Input abstract val cmake: Property<String>
    @get:Input @get:Optional abstract val ninja: Property<String>
    @get:Input abstract val javaHome: Property<String>
    @get:Input abstract val compilerEnv: MapProperty<String, String>
    @get:OutputFile abstract val library: RegularFileProperty

    @TaskAction
    fun build() {
        val dir = cmakeDir.get().asFile.apply { mkdirs() }
        val env = compilerEnv.get() + ("JAVA_HOME" to javaHome.get())
        val configure = listOf(
            cmake.get(), "-S", sourceDir.get().asFile.path, "-B", dir.path, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
        ) + listOfNotNull(ninja.orNull?.let { "-DCMAKE_MAKE_PROGRAM=$it" })
        val stamp = dir.resolve("atlas-configure.txt")
        val wanted = (configure + env.entries.sortedBy { it.key }.map { "${it.key}=${it.value}" }).joinToString("\n")
        if (!dir.resolve("build.ninja").isFile || !stamp.isFile || stamp.readText() != wanted) {
            exec.exec {
                environment(env)
                commandLine(configure)
            }
            stamp.writeText(wanted)
        }
        exec.exec {
            environment(env)
            commandLine(cmake.get(), "--build", dir.path, "--target", "atlastransit")
        }
        check(library.get().asFile.isFile) { "the planner's host build made no ${library.get().asFile}" }
    }
}

val transitDir: File = layout.projectDirectory.asFile
val transitHost = tasks.register<TransitHostBuild>("transitHost") {
    description = "Builds the planner's host library (libatlastransit_host) for the module's JVM tests."
    sources.from(fileTree(transitDir.resolve("jni")))
    sources.from(fileTree(transitDir.resolve("abi")) { include("Cargo.toml", "Cargo.lock", "src/**", "include/**") })
    sources.from(fileTree(transitDir.resolve("planner")) { include("Cargo.toml", "src/**") })
    // the Rust it is built with, and the engine's function that builds it (jni/CMakeLists.txt includes it)
    sources.from(rootProject.layout.projectDirectory.file("rust-toolchain.toml"))
    sources.from(rootProject.layout.projectDirectory.file("mapcore/cpp/cmake/Rust.cmake"))
    sources.from(rootProject.layout.projectDirectory.file("mapcore/tools.properties"))
    sourceDir.set(transitDir.resolve("jni"))
    cmakeDir.set(layout.buildDirectory.dir("host"))
    cmake.set(cmakeExe)
    ninjaExe?.let { ninja.set(it) }
    javaHome.set(testJdk)
    compilerEnv.set(compilerEnvironment)
    library.set(layout.buildDirectory.file("host/libatlastransit_host.${if (isMac) "dylib" else "so"}"))
}

dependencies {
    testImplementation(libs.junit)
}

// Every variant's unit tests are the same JVM tests against the one host build.
tasks.withType<Test>().configureEach {
    dependsOn(transitHost)
    val library = transitHost.flatMap { it.library }
    inputs.file(library).withPropertyName("transitHostLibrary").withPathSensitivity(PathSensitivity.NONE)
    val data = transitDir.resolve("planner/tests/data")
    val expected = transitDir.resolve("abi/tests/host.expected")
    val header = transitDir.resolve("abi/include/atlas_transit.h")
    inputs.files(fileTree(data) { include("*.tt") }).withPropertyName("timetables").withPathSensitivity(PathSensitivity.RELATIVE)
    inputs.file(expected).withPropertyName("hostExpected").withPathSensitivity(PathSensitivity.NONE)
    inputs.file(header).withPropertyName("header").withPathSensitivity(PathSensitivity.NONE)
    jvmArgumentProviders.add(CommandLineArgumentProvider { listOf("-Datlas.transit.host=${library.get().asFile.absolutePath}") })
    systemProperty("atlas.transit.data", data.path)
    systemProperty("atlas.transit.expected", expected.path)
    systemProperty("atlas.transit.header", header.path)
    // a country's timetable for TimingTest, which then runs every time it is asked; and how many pairs it asks
    providers.systemProperty("atlas.transit.file").orNull?.let {
        systemProperty("atlas.transit.file", it)
        outputs.upToDateWhen { false }
    }
    providers.systemProperty("atlas.transit.pairs").orNull?.let { systemProperty("atlas.transit.pairs", it) }
    testLogging { showStandardStreams = true }
}
