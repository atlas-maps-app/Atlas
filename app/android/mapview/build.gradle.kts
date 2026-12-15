plugins {
    alias(libs.plugins.android.library)
    alias(libs.plugins.compose.compiler)
    alias(libs.plugins.roborazzi)
}

android {
    namespace = "app.atlas.mapview"
    compileSdk = 37
    defaultConfig { minSdk = 29 }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    buildFeatures { compose = true }
    testOptions {
        unitTests {
            // Robolectric draws real pixels (native graphics) at SDK 34, the highest JDK 17 runs.
            isIncludeAndroidResources = true
            isReturnDefaultValues = true
            all {
                it.maxHeapSize = "2g"
                it.systemProperty("robolectric.graphicsMode", "NATIVE")
                it.systemProperty("robolectric.pixelCopyRenderMode", "hardware")
                it.systemProperty("atlas.repo", rootProject.file("../..").absolutePath)
                // The files these tests read outside the module, so that a change to one alone runs them again. The canal
                // ring's pack and the Westerkerk's, whose names TextShapingTest shapes (it is skipped without the first),
                // and the file it holds Android's shaping to; the font LabelSpritesTest draws with; the passes' names
                // MapBenchTest holds VK bench's to.
                it.inputs.files(rootProject.file("../../cache/packs/regions/grachten.atlas"))
                    .withPropertyName("canalRingPack").withPathSensitivity(PathSensitivity.NONE)
                it.inputs.files(rootProject.file("mapcore/cpp/tests/text/android_shaping.txt"))
                    .withPropertyName("androidShaping").withPathSensitivity(PathSensitivity.NONE)
                it.inputs.files(rootProject.file("app/src/main/assets/packs/amsterdam.atlas"))
                    .withPropertyName("westerkerkPack").withPathSensitivity(PathSensitivity.NONE)
                it.inputs.files(rootProject.file("app/src/main/res/font/instrument_serif_italic.ttf"))
                    .withPropertyName("serifItalic").withPathSensitivity(PathSensitivity.NONE)
                it.inputs.files(rootProject.file("mapcore/cpp/frame/PassRegistry.cpp"))
                    .withPropertyName("passRegistry").withPathSensitivity(PathSensitivity.NONE)
                // Screenshot tests always record, so a plain test run leaves the PNGs to look at (CI keeps them).
                it.systemProperty("roborazzi.test.record", "true")
                it.systemProperty("atlas.shots", layout.buildDirectory.dir("outputs/roborazzi").get().asFile.absolutePath)
            }
        }
    }
}

dependencies {
    // The port of render/ the core's moment and the packs' readers still come from (ENGINE.md step 7 moves them).
    api(project(":render"))
    api(project(":places"))
    // The map's core (plan-vector D19): the C++23 Vulkan engine and its Kotlin façade.
    api(project(":mapcore"))
    // The world's index (world.idx: ENGINE.md step 5), read as the packer writes it.
    implementation(project(":tiles"))
    implementation(libs.androidx.core)
    implementation(platform(libs.androidx.compose.bom))
    implementation(libs.androidx.compose.ui)
    implementation(libs.androidx.compose.ui.graphics)
    implementation(libs.androidx.compose.foundation)
    implementation(libs.kotlinx.coroutines.android)
    testImplementation(libs.junit)
    // The anchors' test fixtures: AnchorCases, the regions' packs the tests read.
    testImplementation(project(":anchor"))
    testImplementation(testFixtures(project(":anchor")))
    testImplementation(libs.robolectric)
    testImplementation(libs.roborazzi)
    testImplementation(libs.roborazzi.compose)
    testImplementation(platform(libs.androidx.compose.bom))
    testImplementation(libs.androidx.compose.ui.test.junit4)
    testImplementation(libs.kotlinx.coroutines.test)
    // Reads the Overpass extract of the Westerkerk area (real trees, streets to route along) in tests.
    testImplementation(libs.kotlinx.serialization.json)
    // The empty activity Compose UI tests host their content in.
    testImplementation(libs.androidx.compose.ui.test.manifest)
}
