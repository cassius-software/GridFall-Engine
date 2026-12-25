#pragma once
// GF_SAVE_FIELDS(a, b, c, ...) declares which members of a class make up its
// persistent state, for the .gsav serializer (src/sim/save_state.hpp).
//
// Put it as the LAST line of the class body: it opens a public section. Each
// archive receives the object, the member names as one string (for error
// messages) and references to the members in declaration order. A member
// that is not listed is caught by gate 26: the layout pass checks that every
// byte of every saved type is either listed or alignment padding.
//
// Types that are trivially copyable need no list - they are written as raw
// bytes (see save_state.hpp for the one exception, ai::AiContext).
#define GF_SAVE_FIELDS(...)                                                      \
public:                                                                          \
    template <class GfArchive_>                                                  \
    void gf_save(GfArchive_& gf_ar_) {                                           \
        gf_ar_.fields(this, #__VA_ARGS__, __VA_ARGS__);                          \
    }
