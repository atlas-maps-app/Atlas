package app.atlas.providers

import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.suspendCancellableCoroutine
import kotlinx.coroutines.withContext
import kotlinx.serialization.DeserializationStrategy
import kotlinx.serialization.SerializationException
import kotlinx.serialization.json.JsonElement
import okhttp3.Cache
import okhttp3.Call
import okhttp3.Callback
import okhttp3.Dns
import okhttp3.FormBody
import okhttp3.Headers
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.Interceptor
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.net.Proxy
import java.net.ProxySelector
import java.net.SocketAddress
import java.net.URI
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException
import kotlin.time.Duration
import kotlin.time.Duration.Companion.seconds

/** The User-Agent every Atlas request carries, as the Overpass, Nominatim, Wikimedia and MET Norway policies ask. */
const val USER_AGENT = "Atlas/0.1 (+https://github.com/atlas-maps-app/Atlas)"

/**
 * The one HTTP client all providers share: a single OkHttp connection pool and disk cache, polite per-host rate limits,
 * and `suspend` calls that cancel the network request when the coroutine is cancelled.
 *
 * Every request passes [gate] first, by its host and the source it is asked for: a request to a host a switched-off
 * source lists, by name, is never sent (a [SwitchedOffException] instead), nor a first request through a switched-off
 * source's view to a host no list names; a host written as numbers, and a redirect's hop to a host no list names, go. The app hands out named views of it only ([of]): each stamps
 * its source on every request ([SourceTag]), and shares the root's pool, cache and limiter. The map's clients build on a
 * view's [client], so the stamp and the gate hold for every request the app sends. What is sent and refused is counted
 * in [asked], by source and host alone.
 */
class Http private constructor(
    /** The OkHttp client this view sends with; other modules may build on it with [OkHttpClient.newBuilder] to share its pool. */
    val client: OkHttpClient,
    /** The per-host limiter, one for the root and all its views; providers call [HostLimiter.penalise] when a server asks them to back off. */
    val limiter: HostLimiter,
    val userAgent: String,
    /** The source this view's requests are asked for ([of]); null for the root, which stamps none. */
    val source: String?,
    /** The root's client, which every view builds on. */
    private val root: OkHttpClient,
    /** What was asked since it was made, per source: one count for the root and all its views. */
    val asked: Asked,
) {
    constructor(
        cacheDir: File? = null,
        cacheBytes: Long = 64L * 1024 * 1024,
        userAgent: String = USER_AGENT,
        connectTimeout: Duration = 10.seconds,
        readTimeout: Duration = 30.seconds,
        callTimeout: Duration = 60.seconds,
        policies: Map<String, HostPolicy> = HostPolicy.DEFAULTS,
        base: OkHttpClient? = null,
        clock: () -> Long = { System.nanoTime() / 1_000_000 },
        /**
         * The id of the switched-off source that holds a request back, from its host and the source it is asked for (its
         * [SourceTag], null where none); null lets it go.
         */
        gate: (host: String, source: String?) -> String? = { _, _ -> null },
        /**
         * The source that lists a host, the request's own source ([SourceTag]) first where it does; null where none does.
         * [asked] counts a request under it, else under the request's own source, with the host as one beyond its list.
         */
        listed: (host: String, source: String?) -> String? = { _, _ -> null },
        asked: Asked = Asked(),
    ) : this(rootClient(cacheDir, cacheBytes, userAgent, connectTimeout, readTimeout, callTimeout, base, gate, listed, asked), HostLimiter(policies, clock), userAgent, null, asked)

    private constructor(client: OkHttpClient, limiter: HostLimiter, userAgent: String, source: String?, asked: Asked) :
        this(client, limiter, userAgent, source, client, asked)

    /**
     * The view of this client for [source], a provider's id: every request it sends, and every request of a client built on
     * its [client], carries [source] as a [SourceTag] (one already stamped keeps its own). The stamp runs before the
     * gate's interceptor, also after [OkHttpClient.newBuilder]; an interceptor put before it on a client built on the view
     * runs first. A view's view is the root's.
     */
    fun of(source: String): Http =
        Http(root.newBuilder().apply { interceptors().add(0, Stamp(source)) }.build(), limiter, userAgent, source, root, asked)

    /** A request builder for [url] with the Atlas User-Agent and JSON accepted. */
    fun request(url: String): Request.Builder = request(url.toHttpUrl())

    fun request(url: HttpUrl): Request.Builder = Request.Builder().url(url).header("User-Agent", userAgent).header("Accept", "application/json")

    /** Sends [request] and reads the whole body, whatever the status code. */
    suspend fun execute(request: Request, timeout: Duration? = null): HttpResponse =
        limiter.withPermit(request.url.host) {
            val call = clientFor(timeout, null).newCall(request)
            call.awaitBody()
        }

    /**
     * Sends [request] and hands the open body stream to [read]; non-2xx answers throw [HttpException] before [read] runs.
     * [timeout] bounds the whole exchange and, unless [stall] is given, each wait for the next bytes too.
     */
    suspend fun <T> stream(request: Request, timeout: Duration? = null, stall: Duration? = null, read: (InputStream) -> T): T =
        limiter.withPermit(request.url.host) {
            val call = clientFor(timeout, stall).newCall(request)
            call.awaitResponse().use { response ->
                call.readCancellably {
                    if (!response.isSuccessful) throw HttpException(response.code, request.url.toString(), response.errorBody())
                    read(response.body.byteStream())
                }
            }
        }

    /**
     * Sends [request] and hands the whole response to [read] on an IO thread, whatever its status: for big downloads
     * that must be streamed and for conditional requests that may answer 304. The response is closed afterwards.
     * A long download gives a generous [timeout] and a short [stall], so a dead connection fails at once.
     */
    suspend fun <T> exchange(request: Request, timeout: Duration? = null, stall: Duration? = null, read: (Response) -> T): T =
        limiter.withPermit(request.url.host) {
            val call = clientFor(timeout, stall).newCall(request)
            call.awaitResponse().use { response -> call.readCancellably { read(response) } }
        }

    /** GET [url] and return the body as text, throwing [HttpException] unless the answer is 2xx. */
    suspend fun text(url: String, headers: Map<String, String> = emptyMap()): String =
        execute(request(url).headers(headers).build()).requireOk().text

    /** GET [url] as a JSON tree; an answer that is not JSON throws [NotJsonException]. */
    suspend fun json(url: String, headers: Map<String, String> = emptyMap()): JsonElement =
        parsedJson(url, text(url, headers)) { ProviderJson.parseToJsonElement(it) }

    /** GET [url] and decode it with [deserializer]; an answer that is not the JSON asked for throws [NotJsonException]. */
    suspend fun <T> json(url: String, deserializer: DeserializationStrategy<T>, headers: Map<String, String> = emptyMap()): T =
        parsedJson(url, text(url, headers)) { ProviderJson.decodeFromString(deserializer, it) }

    /** POST a form and return the response, whatever its status. */
    suspend fun postForm(url: String, fields: Map<String, String>, timeout: Duration? = null): HttpResponse {
        val form = FormBody.Builder().apply { fields.forEach { (k, v) -> add(k, v) } }.build()
        return execute(request(url).post(form).build(), timeout)
    }

    /**
     * [client] with [timeout] for the whole call and [stall], else [timeout], for each wait between bytes: Overpass,
     * for one, sends nothing until its answer is ready.
     */
    private fun clientFor(timeout: Duration?, stall: Duration?): OkHttpClient =
        if (timeout == null && stall == null) client
        else client.newBuilder().apply {
            (stall ?: timeout)?.let { readTimeout(it.inWholeMilliseconds, TimeUnit.MILLISECONDS) }
            timeout?.let { callTimeout(it.inWholeMilliseconds + 15_000, TimeUnit.MILLISECONDS) }
        }.build()

    private fun Request.Builder.headers(map: Map<String, String>): Request.Builder = apply { map.forEach { (k, v) -> header(k, v) } }

    companion object {
        /**
         * The root's client: the timeouts, the cache, and the gate, four times over. The first application interceptor
         * asks it by the request's host and source (and adds the User-Agent). A redirect is followed below the application
         * interceptors, so each hop is asked again by its host alone: by the proxy selector ([GatedProxies]), before a proxy
         * is told the hop's name, which gives a refused hop no proxy; in the name lookup, which then refuses it before it is
         * looked up or connected to; and in a network interceptor, for a hop that would reuse a connection already open.
         * All of it by name: a host written as numbers is in no list and goes, by design, as a hop to a host no list names
         * goes, as the request did. An answer from the cache makes no hop.
         *
         * The network interceptor counts each hop it lets go in [asked] (by [listed], else the request's source, with the
         * host beyond its list); the first interceptor counts a request refused, wherever below it was, once.
         */
        private fun rootClient(
            cacheDir: File?, cacheBytes: Long, userAgent: String, connectTimeout: Duration, readTimeout: Duration, callTimeout: Duration,
            base: OkHttpClient?, gate: (host: String, source: String?) -> String?, listed: (host: String, source: String?) -> String?,
            asked: Asked,
        ): OkHttpClient {
            val lookup = base?.dns ?: Dns.SYSTEM
            return (base?.newBuilder() ?: OkHttpClient.Builder())
                .connectTimeout(connectTimeout.inWholeMilliseconds, TimeUnit.MILLISECONDS)
                .readTimeout(readTimeout.inWholeMilliseconds, TimeUnit.MILLISECONDS)
                .callTimeout(callTimeout.inWholeMilliseconds, TimeUnit.MILLISECONDS)
                .apply { if (cacheDir != null) cache(Cache(cacheDir, cacheBytes)) }
                .addInterceptor { chain ->
                    val req = chain.request()
                    gate(req.url.host, req.tag(SourceTag::class.java)?.id)?.let { asked.refused(it); throw SwitchedOffException(it, req.url.host) }
                    try {
                        chain.proceed(if (req.header("User-Agent") == null) req.newBuilder().header("User-Agent", userAgent).build() else req)
                    } catch (e: SwitchedOffException) {
                        // a hop refused, in the name lookup or at the network interceptor
                        asked.refused(e.source)
                        throw e
                    }
                }
                .proxySelector(GatedProxies { host -> gate(host, null) != null })
                .dns { host -> gate(host, null)?.let { throw SwitchedOffException(it, host) } ?: lookup.lookup(host) }
                .addNetworkInterceptor { chain ->
                    val req = chain.request()
                    gate(req.url.host, null)?.let { throw SwitchedOffException(it, req.url.host) }
                    val named = req.tag(SourceTag::class.java)?.id
                    val by = listed(req.url.host, named)
                    (by ?: named)?.let { asked.sent(it, beyond = req.url.host.takeIf { by == null }) }
                    chain.proceed(req)
                }
                .build()
        }

        /**
         * How much of a failed answer's body [HttpException.body] keeps: enough for the reason, which some servers put
         * past an HTML preamble (Overpass's comes after 500 characters), and never a whole big download.
         */
        const val MAX_ERROR_BODY = 4_096
    }
}

/** The start of a failed answer's body, read without loading the rest. */
internal fun Response.errorBody(): String = peekBody(Http.MAX_ERROR_BODY.toLong()).string().take(Http.MAX_ERROR_BODY)

/** A finished HTTP exchange with its whole body. */
class HttpResponse(val code: Int, val headers: Headers, val body: ByteArray, val url: String, val fromCache: Boolean = false) {
    val ok: Boolean get() = code in 200..299
    val text: String by lazy { body.toString(Charsets.UTF_8) }

    /** The body as a JSON tree; a body that is not JSON throws [NotJsonException]. */
    fun json(): JsonElement = parsedJson(url, text) { ProviderJson.parseToJsonElement(it) }

    /** Throws [HttpException] unless the status is 2xx; returns this for chaining. */
    fun requireOk(): HttpResponse = if (ok) this else throw HttpException(code, url, text.take(Http.MAX_ERROR_BODY))
}

/** The source a request is asked for, by its provider id: stamped on it as a tag by a named view of [Http] ([Http.of]). */
class SourceTag(val id: String) {
    override fun toString() = id
}

/**
 * The root's proxy selector, asked by OkHttp whenever it plans new routes to a host, for a first request as for a hop,
 * before a proxy is told its name or any name is looked up (with an HTTP proxy the lookup is the proxy's, with a SOCKS
 * proxy there is none, so the gated lookup alone would not hold the hop). A connection taken from the pool asks nothing:
 * a request on it to a refused host meets the gate's network interceptor. A host a switched-off source holds ([refused], by name) gets no proxy: it meets the gated name lookup
 * next and is refused there, before any connection, and counted where the others are. Any other host is handed to the
 * system's selector, read at each ask (none: no proxy), and so is a failed connection, so a proxy's failover is the
 * system's as before. It throws nothing of its own: OkHttp 5.5's `RouteSelector` takes an `IllegalArgumentException`
 * from `select` as no proxy, and any other leaves its planner a route still to try, asked again. The system's selector
 * it hands on to may throw, as it might before this one.
 */
private class GatedProxies(private val refused: (host: String) -> Boolean) : ProxySelector() {
    private fun system(): ProxySelector? = getDefault()?.takeIf { it !== this }

    override fun select(uri: URI): List<Proxy> {
        val host = uri.host
        if (host != null && refused(host)) return listOf(Proxy.NO_PROXY)
        return system()?.select(uri)?.takeIf { it.isNotEmpty() } ?: listOf(Proxy.NO_PROXY)
    }

    override fun connectFailed(uri: URI, sa: SocketAddress, ioe: IOException) {
        system()?.connectFailed(uri, sa, ioe)
    }
}

/** Stamps [source] on each request that carries no [SourceTag] yet. */
private class Stamp(private val source: String) : Interceptor {
    override fun intercept(chain: Interceptor.Chain): Response {
        val req = chain.request()
        return chain.proceed(if (req.tag(SourceTag::class.java) != null) req else req.newBuilder().tag(SourceTag::class.java, SourceTag(source)).build())
    }
}

/** A request to [host], whose source [source] the user switched off (Settings · Data): it was never sent. */
class SwitchedOffException(val source: String, val host: String) : IOException("$source is switched off: nothing was sent to $host")

/** A server answered with a status other than 2xx. */
class HttpException(val code: Int, val url: String, val body: String) : IOException("HTTP $code from ${url.substringBefore('?')}: ${body.take(200)}")

/**
 * An answer that is not the JSON asked for: a Wi-Fi's sign-in page answers 200 too, and so does a server's error page now
 * and then. It is an IOException, so it fails wherever an unreachable server does. Until 30 October the parser's own
 * exception went past those catches: a search lost its offline results to such a page, and a screen could close the app.
 */
class NotJsonException(val url: String, body: String, cause: Throwable) :
    IOException("${url.substringBefore('?')} answered something that is not the JSON asked for: ${body.take(120)}", cause)

/** [parse] of [text], the answer from [url]; a parser's failure becomes [NotJsonException]. */
internal inline fun <T> parsedJson(url: String, text: String, parse: (String) -> T): T = try {
    parse(text)
} catch (e: SerializationException) {
    throw NotJsonException(url, text, e)
}

/** Enqueues the call, resumes with the response, and cancels the call if the coroutine is cancelled. */
private suspend fun Call.awaitResponse(): Response = suspendCancellableCoroutine { cont ->
    cont.invokeOnCancellation { cancel() }
    enqueue(object : Callback {
        override fun onFailure(call: Call, e: IOException) {
            if (cont.isActive) cont.resumeWithException(e)
        }

        override fun onResponse(call: Call, response: Response) {
            cont.resume(response) { _, r, _ -> r.close() }
        }
    })
}

/**
 * Runs the blocking [block] (reading a response body) on an IO thread. A blocked socket read ignores coroutine
 * cancellation, so cancelling the coroutine cancels the call instead, which closes the socket and ends the read at once:
 * a 15-minute national download or a city-sized Overpass stream stops when its screen goes away.
 */
private suspend fun <T> Call.readCancellably(block: () -> T): T = coroutineScope {
    val reading = AtomicBoolean(true)
    val call = this@readCancellably
    val watcher = launch(start = CoroutineStart.UNDISPATCHED) {
        try {
            awaitCancellation()
        } finally {
            if (reading.get()) call.cancel()
        }
    }
    try {
        withContext(Dispatchers.IO) { block() }
    } catch (e: IOException) {
        // If the read failed because the call was cancelled under it, report the cancellation, not a network error.
        currentCoroutineContext().ensureActive()
        throw e
    } finally {
        reading.set(false)
        watcher.cancel()
    }
}

/** Like [awaitResponse] but reads the body on OkHttp's own thread, so the caller never blocks. */
private suspend fun Call.awaitBody(): HttpResponse = suspendCancellableCoroutine { cont ->
    cont.invokeOnCancellation { cancel() }
    enqueue(object : Callback {
        override fun onFailure(call: Call, e: IOException) {
            if (cont.isActive) cont.resumeWithException(e)
        }

        override fun onResponse(call: Call, response: Response) {
            val result = try {
                response.use { HttpResponse(it.code, it.headers, it.body.bytes(), it.request.url.toString(), it.cacheResponse != null && it.networkResponse == null) }
            } catch (e: IOException) {
                if (cont.isActive) cont.resumeWithException(e)
                return
            }
            if (cont.isActive) cont.resume(result)
        }
    })
}
