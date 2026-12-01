package app.atlas.route.cells

import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.buildJsonArray
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put
import kotlinx.serialization.json.putJsonArray
import kotlinx.serialization.json.putJsonObject
import java.io.BufferedOutputStream
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.time.Instant
import kotlin.system.exitProcess

/**
 * Cuts BRouter's 5° files to a region: the cells its outline meets, published as `<region>.routing` and
 * `<region>.routing.idx` (CELLS.md). No network: the files, the outline and the region's id come in as paths and names.
 */
object CellCutter {

    /** What a cut made, for the build's log and the pack's checks. */
    data class Summary(
        val region: String,
        val routing: File,
        val index: File,
        val indexBytes: Long,
        val routingBytes: Long,
        val squares: Int,
        val cellsListed: Int,
        val cellsListedWithData: Int,
        val cellsSeen: Int,
        val cellsWithDataSeen: Int,
        val bytesSeen: Long,
        val largest: Triple<Int, Double, Double>?,
        val sources: List<SourceSummary>,
        val absent: List<String>,
    ) {
        fun json(): JsonObject = buildJsonObject {
            put("region", region)
            put("format", CellIndex.FORMAT)
            putJsonObject("routing") { put("name", routing.name); put("bytes", routingBytes) }
            putJsonObject("index") { put("name", index.name); put("bytes", indexBytes) }
            put("squares", squares)
            put("cellsListed", cellsListed)
            put("cellsListedWithData", cellsListedWithData)
            put("cellsSeen", cellsSeen)
            put("cellsWithDataSeen", cellsWithDataSeen)
            put("bytesSeen", bytesSeen)
            if (largest != null) putJsonObject("largestCell") {
                put("bytes", largest.first); put("lon", largest.second); put("lat", largest.third)
            }
            putJsonArray("sources") {
                for (s in sources) add(buildJsonObject {
                    put("name", s.name)
                    put("bytes", s.bytes)
                    put("creationTime", s.creationTime)
                    put("created", Instant.ofEpochMilli(s.creationTime).toString())
                    put("lookupVersion", s.lookupVersion)
                    put("minorVersion", s.minorVersion)
                    put("elevationType", s.elevationType.toInt())
                })
            }
            put("absent", buildJsonArray { for (a in absent) add(kotlinx.serialization.json.JsonPrimitive(a)) })
        }
    }

    data class SourceSummary(val name: String, val bytes: Long, val creationTime: Long, val lookupVersion: Int, val minorVersion: Int, val elevationType: Byte)

    /**
     * Cuts [sources] to [outline] into [outDir]. Refuses (an [IOException]) a source of the old format, a damaged one, one
     * whose versions [lookups] refuse ([LookupVersion.refusal]), two sources of one square, or a cell whose checksum is wrong: a phone could
     * not read what it would publish. And a source whose elevation type is not [ELEVATION_TYPE]: its terrain may not be
     * passed on. A square the outline meets in no given source is not listed, and named in `absent`.
     */
    fun cut(sources: List<File>, outline: Outline, region: String, outDir: File, lookups: LookupVersion = LookupVersion.vendored): Summary {
        require(REGION.matches(region)) { "not a region id: $region" }
        require(sources.isNotEmpty()) { "no source files" }
        val files = ArrayList<Rd5File>()
        try {
            for (s in sources) files += Rd5File(s)
            for (f in files) lookups.refusal(f.lookupVersion, f.minorVersion)?.let { throw IOException("${f.name}: $it") }
            for (f in files) {
                if (f.elevationType != ELEVATION_TYPE) throw IOException(
                    "${f.name}: elevation type ${f.elevationType}, not 1: only type 1 (BRouter's 1-arc-second terrain, made from " +
                        "Sonny's models, CC BY 4.0) may be passed on; type 3 is CGIAR's SRTM, which may not be without CIAT's written permission"
                )
            }
            val first = files.first()
            for (f in files) if (f.minorVersion != first.minorVersion) throw IOException("${f.name}: minor version ${f.minorVersion}, ${first.name} has ${first.minorVersion}")
            files.groupBy { it.name }.values.firstOrNull { it.size > 1 }?.let { throw IOException("${it.first().name} given twice") }

            val wanted = outline.cells()
            // squares in the .routing's order: latitude, then longitude
            val keys = wanted.keys.sortedWith(compareBy({ Outline.latDegreeOf(it) }, { Outline.lonDegreeOf(it) }))
            outDir.mkdirs()
            val routing = File(outDir, "$region.routing")
            val index = File(outDir, "$region.routing.idx")
            val routingPart = File(outDir, "$region.routing.part")
            val indexPart = File(outDir, "$region.routing.idx.part")
            val squares = ArrayList<CellSquare>()
            val absent = sortedSetOf<String>()
            var offset = 0L
            var listed = 0
            var withData = 0
            var largest: Triple<Int, Double, Double>? = null
            val idx = try {
                BufferedOutputStream(FileOutputStream(routingPart), 1 shl 20).use { out ->
                    for (key in keys) {
                        val lonDeg = Outline.lonDegreeOf(key)
                        val latDeg = Outline.latDegreeOf(key)
                        val holders = files.withIndex().filter { it.value.tileIndex(lonDeg, latDeg) >= 0 }
                        if (holders.isEmpty()) {
                            absent += Rd5File.nameOf(lonDeg, latDeg)
                            continue
                        }
                        val (src, file) = holders.single()
                        val sq = file.square(file.tileIndex(lonDeg, latDeg))
                        val sizes = HashMap<Int, Int>()
                        val bits = wanted.getValue(key)
                        var s = bits.nextSetBit(0)
                        while (s >= 0) {
                            val size = sq?.size(s) ?: 0
                            if (size > 0) {
                                val at = sq!!.start(s)
                                if (!CellCheck.valid(sq.bytes, at, size)) throw IOException("${file.name}: the cell at ${where(lonDeg, latDeg, s)} has a wrong checksum")
                                out.write(sq.bytes, at, size)
                                withData++
                                if (largest == null || size > largest.first) largest = Triple(size, lonOf(lonDeg, s), latOf(latDeg, s))
                            }
                            sizes[s] = size
                            listed++
                            s = bits.nextSetBit(s + 1)
                        }
                        val square = CellSquare.of(lonDeg, latDeg, src, offset, sizes)
                        squares += square
                        offset += square.bytes
                    }
                }
                val written = CellIndex(
                    region, first.lookupVersion, first.minorVersion, offset,
                    files.map { CellSourceFile(it.name, it.creationTime, it.elevationType) }, squares,
                ).write()
                indexPart.writeBytes(written)
                move(routingPart, routing)
                move(indexPart, index)
                written
            } catch (e: Exception) {
                // a refusal halfway (a cell's checksum) or a failed write leaves nothing in the region's names
                routingPart.delete()
                indexPart.delete()
                throw e
            }

            var seen = 0
            var seenWithData = 0
            var bytesSeen = 0L
            for (f in files) for (t in 0 until 25) {
                val sq = f.square(t) ?: continue
                for (c in 0 until CellSquare.CELLS) {
                    seen++
                    val size = sq.size(c)
                    if (size > 0) { seenWithData++; bytesSeen += size }
                }
            }
            return Summary(
                region, routing, index, idx.size.toLong(), offset, squares.size, listed, withData, seen, seenWithData, bytesSeen, largest,
                files.map { SourceSummary(it.name, it.length, it.creationTime, it.lookupVersion, it.minorVersion, it.elevationType) },
                absent.toList(),
            )
        } finally {
            files.forEach { it.close() }
        }
    }

    /** The 5° files the cut of [outline] reads: those holding a cell it meets. */
    fun filesFor(outline: Outline): List<String> =
        outline.cells().keys.map { Rd5File.nameOf(Outline.lonDegreeOf(it), Outline.latDegreeOf(it)) }.distinct().sorted()

    /** The 5° files a box (west, south, east, north in degrees) touches, its edges included. */
    fun filesFor(west: Double, south: Double, east: Double, north: Double): List<String> {
        require(west <= east && south <= north) { "not a box: $west,$south,$east,$north" }
        val out = sortedSetOf<String>()
        val w = Math.floorDiv(Math.floor(west + 180).toInt(), 5) * 5
        val e = Math.floorDiv(Math.floor(east + 180).toInt().coerceAtMost(359), 5) * 5
        val s = Math.floorDiv(Math.floor(south + 90).toInt(), 5) * 5
        val n = Math.floorDiv(Math.floor(north + 90).toInt().coerceAtMost(179), 5) * 5
        for (x in w..e step 5) for (y in s..n step 5) out += Rd5File.nameOf(x, y)
        return out.toList()
    }

    private fun lonOf(lonDegree: Int, subIdx: Int) = lonDegree - 180 + (subIdx % 32) / 32.0
    private fun latOf(latDegree: Int, subIdx: Int) = latDegree - 90 + (subIdx / 32) / 32.0
    private fun where(lonDegree: Int, latDegree: Int, subIdx: Int) = "%.5f,%.5f".format(java.util.Locale.ROOT, lonOf(lonDegree, subIdx), latOf(latDegree, subIdx))

    private fun move(from: File, to: File) {
        if (!from.renameTo(to)) {
            to.delete()
            if (!from.renameTo(to)) throw IOException("could not write $to")
        }
    }

    val REGION = Regex("[a-z0-9][a-z0-9_-]*")

    /**
     * The only elevation type the cutter passes on (the rd5 trailer's last byte): BRouter's 1-arc-second terrain, made
     * from Sonny's LiDAR models (CC BY 4.0). Type 3, CGIAR's SRTM, may not be passed on without CIAT's written permission.
     */
    const val ELEVATION_TYPE: Byte = 1

    private const val USAGE = """usage:
  cut --region <id> --poly <outline.poly> --out <folder> [--summary <file.json>] <E0_N50.rd5> ...
      writes <folder>/<id>.routing and <folder>/<id>.routing.idx, and the summary as JSON (to standard out without --summary)
  files --poly <outline.poly> | --bbox <west,south,east,north>
      prints the names of the 5° files the cut reads (with --poly) or the box touches, one a line"""

    /** The Gradle task `:route:routingCells` runs this, with `--args`. */
    @JvmStatic
    fun main(args: Array<String>) {
        try {
            run(args.toList())
        } catch (e: IllegalArgumentException) {
            System.err.println(e.message)
            System.err.println(USAGE)
            exitProcess(64)
        } catch (e: IOException) {
            System.err.println("routing cells: ${e.message}")
            exitProcess(1)
        }
    }

    internal fun run(args: List<String>, print: (String) -> Unit = ::println) {
        val command = args.firstOrNull() ?: throw IllegalArgumentException("no command")
        val opts = HashMap<String, String>()
        val rest = ArrayList<String>()
        var k = 1
        while (k < args.size) {
            val a = args[k]
            if (a.startsWith("--")) {
                opts[a.removePrefix("--")] = args.getOrNull(k + 1) ?: throw IllegalArgumentException("$a needs a value")
                k += 2
            } else {
                rest += a
                k++
            }
        }
        fun opt(name: String) = opts[name] ?: throw IllegalArgumentException("--$name is needed")
        when (command) {
            "cut" -> {
                val summary = cut(rest.map(::File), Outline.parsePoly(File(opt("poly")).readText()), opt("region"), File(opt("out")))
                val json = Json { prettyPrint = true }.encodeToString(JsonObject.serializer(), summary.json())
                val to = opts["summary"]
                if (to != null) File(to).writeText(json + "\n") else print(json)
            }
            "files" -> {
                val names = when {
                    opts["poly"] != null -> filesFor(Outline.parsePoly(File(opts.getValue("poly")).readText()))
                    opts["bbox"] != null -> {
                        val b = opts.getValue("bbox").split(',').map { it.trim().toDoubleOrNull() ?: throw IllegalArgumentException("not a box: ${opts["bbox"]}") }
                        if (b.size != 4) throw IllegalArgumentException("not a box: ${opts["bbox"]}")
                        filesFor(b[0], b[1], b[2], b[3])
                    }
                    else -> throw IllegalArgumentException("--poly or --bbox is needed")
                }
                names.forEach(print)
            }
            else -> throw IllegalArgumentException("unknown command $command")
        }
    }
}
