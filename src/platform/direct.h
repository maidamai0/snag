/** \file direct.h
 * \brief Optional native HTTP transport. No browser cookie store or application
 * state is shared with the network callbacks. The manager owns each handle.
 */
#pragma once

#include <memory>
#include <string>
#include "resolve.h"

enum class direct_state { pending, media, unsupported, failed };

struct direct_result {
    direct_state state = direct_state::pending;
    std::string extension;
    std::string path;
    std::string error;
    long long size = -1;
    long long bytes = 0;
};

class direct_transfer {
public:
    /** \brief Destruction cancels the task and prevents any further file writes. */
    virtual ~direct_transfer() = default;

    /** \brief An empty folder requests only a small sample. Null means use the
     * existing portable transport. The page URL remains the queue identity. */
#ifdef __APPLE__
    static std::unique_ptr<direct_transfer> start(const char *page, const resolved_media &media,
                                                  const char *folder = "", double limit = 0);
#else
    static std::unique_ptr<direct_transfer> start(const char *, const resolved_media &,
                                                  const char * = "", double = 0) { return {}; }
#endif

    /** \brief Poll without waiting for the network. A finished file is already closed. */
    virtual direct_result poll() = 0;

    /** \brief Suspend the current request without giving up its place in the queue. */
    virtual void pause(bool paused) = 0;
};
