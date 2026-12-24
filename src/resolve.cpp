/**
 * \file resolve.cpp
 * \brief The resolver table and one resolver per kind of page.
 */
#include "resolve.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "jobs.h"

static const char USER_AGENT[] =
    "Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 "
    "(KHTML, like Gecko) Version/18.0 Safari/605.1.15";

/**
 * \brief One kind of page: how to recognise it, fetch it and read the reply.
 */
typedef struct {
    bool (*matches)(const std::string &page);
    bool (*spawn)(const std::string &page, child_proc *out);
    bool (*parse)(const char *output, std::string *url, std::string *title);
} resolver;


/**
 * \brief True for an http or https URL.
 */
static bool is_http_url(const std::string &s) {
    return s.rfind("http://", 0) == 0 || s.rfind("https://", 0) == 0;
}

/**
 * \brief Decode the JSON string that starts just after its opening quote.
 *
 * Only ASCII \\u escapes are decoded, which is all a URL can hold. Returns an
 * empty string for anything else, or when the closing quote is missing.
 */
static std::string json_string(const char *p) {
    std::string out;
    for (; *p && *p != '"'; p++) {
        if (*p != '\\') { out += *p; continue; }
        p++;
        if (*p == '/' || *p == '\\' || *p == '"') { out += *p; continue; }
        if (*p != 'u' || strlen(p) < 5) return "";
        long code = strtol(std::string(p + 1, 4).c_str(), nullptr, 16);
        if (code < 0x20 || code > 0x7e) return "";
        out += (char)code;
        p += 4;
    }
    return *p == '"' ? out : "";
}

/**
 * \brief Decode the HTML entities that appear in attribute values.
 */
static std::string html_unescape(const std::string &s) {
    static const struct { const char *name; char ch; } entities[] = {
        { "&amp;", '&' }, { "&quot;", '"' }, { "&#34;", '"' },
        { "&#39;", '\'' }, { "&#039;", '\'' }, { "&lt;", '<' }, { "&gt;", '>' },
    };
    std::string out;
    for (size_t i = 0; i < s.size();) {
        bool found = false;
        for (const auto &e : entities) {
            size_t n = strlen(e.name);
            if (s.compare(i, n, e.name) != 0) continue;
            out += e.ch;
            i += n;
            found = true;
            break;
        }
        if (!found) out += s[i++];
    }
    return out;
}


/**
 * \brief Video id of a ".../comic/index/detail?video_key=N" page, or empty.
 *
 * The host is not checked: the same site runs on many changing domains.
 */
static std::string comic_id(const std::string &page) {
    static const char path[] = "/comic/index/detail?";
    if (!is_http_url(page)) return "";
    size_t slash = page.find('/', page.find("://") + 3);
    if (slash == std::string::npos || page.compare(slash, sizeof path - 1, path) != 0) return "";
    size_t key = page.find("video_key=", slash);
    if (key == std::string::npos || (page[key - 1] != '?' && page[key - 1] != '&')) return "";
    key += strlen("video_key=");
    size_t end = page.find_first_not_of("0123456789", key);
    return page.substr(key, end == std::string::npos ? end : end - key);
}

static bool comic_matches(const std::string &page) {
    return !comic_id(page).empty();
}

/**
 * \brief Ask the playback API for the stream, then fetch the page for its title.
 */
static bool comic_spawn(const std::string &page, child_proc *out) {
    std::string origin = page.substr(0, page.find('/', page.find("://") + 3));
    std::string api = origin + "/api/videos/" + comic_id(page) + "/playback";
    const char *argv[] = {
        "curl", "-s", "--globoff", "--max-time", "20", "-A", USER_AGENT,
        "-e", page.c_str(), "-H", "Content-Type: application/json",
        "--data", "{}", api.c_str(),
        "--next", "-s", "--globoff", "--max-time", "20", "-A", USER_AGENT,
        page.c_str(), nullptr
    };
    return proc_spawn(argv, true, out);
}

/**
 * \brief Read streams.main from the API reply and the title from the page.
 */
static bool comic_parse(const char *output, std::string *url, std::string *title) {
    static const char main_key[] = "\"main\":\"";
    static const char title_key[] = "data-video_title=\"";
    const char *streams = strstr(output, "\"streams\":");
    const char *main = streams ? strstr(streams, main_key) : nullptr;
    if (!main) return false;
    *url = json_string(main + sizeof main_key - 1);

    const char *t = strstr(output, title_key);
    if (t) {
        t += sizeof title_key - 1;
        *title = html_unescape(std::string(t, strcspn(t, "\"")));
    }
    return true;
}


/** Add an entry here to support another kind of page. First match wins. */
static const resolver resolvers[] = {
    { comic_matches, comic_spawn, comic_parse },
};

/**
 * \brief Resolver for a page, or nullptr when none knows it.
 */
static const resolver *find_resolver(const std::string &page) {
    for (const resolver &r : resolvers)
        if (r.matches(page)) return &r;
    return nullptr;
}

/**
 * \brief Start the fetch for the resolver that knows this page.
 */
bool resolve_spawn(const char *page_url, child_proc *out) {
    const resolver *r = find_resolver(page_url);
    return r && r->spawn(page_url, out);
}

/**
 * \brief Parse the fetched output and check the URL before handing it out.
 */
bool resolve_parse(const char *page_url, const char *output, resolved_media *out) {
    const resolver *r = find_resolver(page_url);
    std::string url, title;
    if (!r || !r->parse(output, &url, &title)) return false;
    if (!is_http_url(url) || url.size() >= sizeof out->url) return false;
    memset(out, 0, sizeof *out);
    snprintf(out->url, sizeof out->url, "%s", url.c_str());
    dl_utf8_copy(out->title, sizeof out->title, title.c_str());
    snprintf(out->referer, sizeof out->referer, "%s", page_url);
    snprintf(out->user_agent, sizeof out->user_agent, "%s", USER_AGENT);
    return true;
}
