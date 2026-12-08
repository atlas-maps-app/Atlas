// BRouter's routing core (https://github.com/abrensch/brouter, MIT, see LICENSE), vendored as source from commit 2989810
// (v1.7.10 + 13, 28 September 2026): the modules util, codec, expressions, mapaccess and core, merged. It is not on Maven Central.
// Atlas's additions: two files of its own, btools.router.AtlasTrackAccess (reads a finished track) and
// btools.mapaccess.CellSource (routing data by cell, app/android/route/CELLS.md), and hooks for the second in four of
// BRouter's files, each between two comments that say ATLAS: NodesCache (the field, fileForSegment, getSegmentFor), OsmFile
// (a square of a cell source), RoutingContext (the field) and RoutingEngine (resetCache hands it on). An update is the copy
// of the five source folders, then these hooks again (grep -rn ATLAS on the old tree); :route's cell tests fail when one is lost.
plugins {
    `java-library`
}

java {
    toolchain { languageVersion.set(JavaLanguageVersion.of(17)) }
}

tasks.withType<JavaCompile>().configureEach {
    options.release.set(11)
    options.encoding = "UTF-8"
    options.compilerArgs.add("-Xlint:none")
}
