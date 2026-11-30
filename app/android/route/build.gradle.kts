plugins {
    alias(libs.plugins.kotlin.jvm)
}

kotlin { jvmToolchain(17) }

dependencies {
    api(project(":core"))
    implementation(project(":brouter"))
    api(libs.kotlinx.coroutines.core)
    implementation(libs.okhttp)
    implementation(libs.kotlinx.serialization.json)
    testImplementation(libs.junit)
    testImplementation(libs.kotlinx.coroutines.test)
    testImplementation(libs.okhttp.mockwebserver)
}

tasks.test {
    maxHeapSize = "1536m"
    // The repo's root, whose data/ holds the shared fixtures (OSM extracts).
    systemProperty("atlas.repo", rootProject.file("../..").absolutePath)
    // BRouter segment files for the real-data tests (they skip when E0_N50.rd5 is missing): the repo's git-ignored cache.
    systemProperty("atlas.segments", System.getProperty("atlas.segments") ?: rootProject.file("../../cache/brouter/segments4").absolutePath)
    System.getProperty("atlas.online")?.let { systemProperty("atlas.online", it) }
    // The routing cells' real-data tests (CELLS.md; they skip without them): a folder of BRouter's 5° files and the
    // Architect's cuts (*.cut0.rd5), a country's .poly, and the routes as lon1,lat1,lon2,lat2,name lines.
    for (p in listOf("atlas.cells.rd5", "atlas.cells.poly", "atlas.cells.pairs")) System.getProperty(p)?.let { systemProperty(p, it) }
}

// Cuts BRouter's 5° files to a region's routing cells, or names the files a cut reads (CELLS.md). No network:
//   ./gradlew -q :route:routingCells --args="cut --region netherlands --poly nl.poly --out out --summary out/cells.json E0_N50.rd5 E5_N50.rd5"
//   ./gradlew -q :route:routingCells --args="files --poly nl.poly"
tasks.register<JavaExec>("routingCells") {
    group = "atlas"
    description = "Cuts BRouter's 5° files to a region's routing cells (CELLS.md)."
    classpath = sourceSets["main"].runtimeClasspath
    mainClass.set("app.atlas.route.cells.CellCutter")
    workingDir = rootProject.projectDir
    maxHeapSize = "1g"
}
