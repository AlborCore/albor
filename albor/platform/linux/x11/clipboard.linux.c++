#include "albor/platform/linux/x11/clipboard.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <poll.h>

#include <xcb/xcb.h>

#include "albor/core/clipboard.h"
#include "albor/platform/linux/x11/clipboard_dispatch.linux.h"
#include "albor/platform/linux/x11/connection.linux.h"
#include "albor/platform/linux/x11/event_dispatch.linux.h"

namespace albor::x11
{
    // the clipboard the event dispatcher reaches, which the process builds once (§3.5)
    class X11Clipboard;

    namespace
    {
        // how long a paste waits for the selection transfer, which a hung owner must not outlive (§3.5)
        constexpr int TRANSFER_TIMEOUT_MS = 500;

        // how long one non blocking wait of a transfer is, which the dispatches interleave with (§3.5)
        constexpr int TRANSFER_SLICE_MS = 10;

        // the payload above which the selection is served through the incr handshake (§3.5)
        constexpr std::size_t INCR_THRESHOLD = 64 * 1024;

        // the bytes one incr property carries, which fits the server's request limit (§3.5)
        constexpr std::size_t INCR_CHUNK = 32 * 1024;

        // the selection atoms the adapter exchanges, which are interned once at construction (§3.5)
        struct Atoms
        {
            // the clipboard selection itself
            xcb_atom_t clipboard = XCB_NONE;

            // the target list a requestor asks for first
            xcb_atom_t targets = XCB_NONE;

            // the utf8 text target
            xcb_atom_t utf8 = XCB_NONE;

            // the latin1 text target
            xcb_atom_t string = XCB_NONE;

            // the legacy text target
            xcb_atom_t text = XCB_NONE;

            // the incremental transfer target
            xcb_atom_t incr = XCB_NONE;

            // the property the requestor writes and reads
            xcb_atom_t property = XCB_NONE;
        };

        // intern one atom, which the connection keeps for the process (§3.5)
        [[nodiscard]] xcb_atom_t intern_atom(xcb_connection_t* connection, const char* name) {
            // the request carries the name once, which the server interns (§3.5)
            const xcb_intern_atom_cookie_t cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen(name)), name);
            // the reply carries the atom, which a failed request leaves absent (§3.5)
            xcb_intern_atom_reply_t* reply = xcb_intern_atom_reply(connection, cookie, nullptr);
            // an atom the server refused carries nothing, which the caller reports (§3.5)
            if (reply == nullptr)
                return XCB_NONE;
            // the atom is read before the reply is released (§3.5)
            const xcb_atom_t atom = reply->atom;
            // the reply is released, because the atom is the only fact it carried (§3.5)
            std::free(reply);
            return atom;
        }

        // turn latin1 bytes into utf8, which the STRING target carries (§3.5)
        [[nodiscard]] std::string latin1_to_utf8(std::string_view bytes) {
            // the output grows at most twice, because every latin1 byte needs two utf8 bytes (§3.5)
            std::string text;
            text.reserve(bytes.size() * 2);
            // every byte becomes its utf8 form, which the requestor reads (§3.5)
            for (const char byte : bytes) {
                // the byte is read unsigned, because latin1 covers the upper half (§3.5)
                const unsigned char value = static_cast<unsigned char>(byte);
                // ascii keeps its single byte, which is the shared range (§3.5)
                if (value < 0x80) {
                    text.push_back(static_cast<char>(value));
                    continue;
                }
                // the upper half becomes the two byte sequence utf8 uses (§3.5)
                text.push_back(static_cast<char>(0xC0 | (value >> 6)));
                text.push_back(static_cast<char>(0x80 | (value & 0x3F)));
            }
            return text;
        }

        // turn utf8 text into latin1, which the STRING and TEXT targets carry (§3.5)
        [[nodiscard]] std::string utf8_to_latin1(std::string_view text) {
            // the output is never longer than the utf8 input (§3.5)
            std::string bytes;
            bytes.reserve(text.size());
            // every character is decoded once, which the target can represent (§3.5)
            for (std::size_t index = 0; index < text.size();) {
                // the lead byte names how many bytes the character occupies (§3.5)
                const unsigned char lead = static_cast<unsigned char>(text[index]);
                // a character above latin1 has no representation, which a question mark stands in for (§3.5)
                std::uint32_t code = 0;
                // the lead byte carries the leading bits, which the continuation bytes extend (§3.5)
                std::size_t length = 0;
                // an ascii byte is the character itself (§3.5)
                if (lead < 0x80) {
                    code = lead;
                    length = 1;
                }
                else if ((lead & 0xE0) == 0xC0) {
                    code = lead & 0x1F;
                    length = 2;
                }
                else if ((lead & 0xF0) == 0xE0) {
                    code = lead & 0x0F;
                    length = 3;
                }
                else if ((lead & 0xF8) == 0xF0) {
                    code = lead & 0x07;
                    length = 4;
                }
                else {
                    // an invalid lead byte becomes the replacement, which no mojibake follows (§3.5)
                    bytes.push_back('?');
                    index++;
                    continue;
                }
                // a character cut short by the end becomes the replacement, which the loop ends on (§3.5)
                if (index + length > text.size()) {
                    bytes.push_back('?');
                    break;
                }
                // every continuation byte carries six bits, which the character accumulates (§3.5)
                bool valid = true;
                for (std::size_t offset = 1; offset < length; offset++) {
                    const unsigned char next = static_cast<unsigned char>(text[index + offset]);
                    // a byte outside the continuation range makes the character invalid (§3.5)
                    if ((next & 0xC0) != 0x80) {
                        valid = false;
                        break;
                    }
                    // the six bits extend the character, which the utf8 layout carries (§3.5)
                    code = (code << 6) | (next & 0x3F);
                }
                // the character advances by its whole width, whether or not it is valid (§3.5)
                index += length;
                // a character above latin1 has no representation, which the replacement covers (§3.5)
                if (!valid || code > 0xFF) {
                    bytes.push_back('?');
                    continue;
                }
                // a latin1 character is one byte, which the target carries (§3.5)
                bytes.push_back(static_cast<char>(code));
            }
            return bytes;
        }

        // every live clipboard, which the dispatcher offers each selection event in building order (§3.5)
        std::vector<X11Clipboard*>& clipboards() {
            // the registry is held for the process, because one connection may carry more than one clipboard (§3.5)
            static std::vector<X11Clipboard*> live;
            return live;
        }
    } // namespace

    // the x11 selection clipboard, which owns the clipboard atom behind the portable surface (§3.5, AD-05)
    class X11Clipboard final : public Clipboard
    {
    public:
        // build the selection over the shared connection, which the loop already dispatches (§3.5)
        explicit X11Clipboard(std::shared_ptr<X11Connection> connection) :
            m_connection(std::move(connection)) {
            // a connection the host refused carries no clipboard, which ready reports (§3.5)
            if (m_connection == nullptr || m_connection->connection() == nullptr)
                return;
            // the atoms are interned once, because every request and event names them (§3.5)
            xcb_connection_t* connection_pointer = m_connection->connection();
            m_atoms.clipboard = intern_atom(connection_pointer, "CLIPBOARD");
            m_atoms.targets = intern_atom(connection_pointer, "TARGETS");
            m_atoms.utf8 = intern_atom(connection_pointer, "UTF8_STRING");
            m_atoms.string = intern_atom(connection_pointer, "STRING");
            m_atoms.text = intern_atom(connection_pointer, "TEXT");
            m_atoms.incr = intern_atom(connection_pointer, "INCR");
            m_atoms.property = intern_atom(connection_pointer, "ALBOR_CLIPBOARD");
            // an atom the server refused leaves no usable selection, which ready reports (§3.5)
            if (m_atoms.clipboard == XCB_NONE || m_atoms.targets == XCB_NONE || m_atoms.utf8 == XCB_NONE || m_atoms.string == XCB_NONE || m_atoms.text == XCB_NONE || m_atoms.incr == XCB_NONE || m_atoms.property == XCB_NONE)
                return;
            // the hidden window owns the selection and carries the property events (§3.5)
            m_window = xcb_generate_id(connection_pointer);
            // property changes are what an incremental transfer waits on (§3.5)
            const std::uint32_t mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
            // the window is one unmapped pixel, because no surface ever presents it (§3.5)
            xcb_create_window(connection_pointer, XCB_COPY_FROM_PARENT, m_window, m_connection->screen()->root, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, XCB_COPY_FROM_PARENT, XCB_CW_EVENT_MASK, &mask);
            // the requests are sent, which the owner and the event loop rely on (§3.5)
            xcb_flush(connection_pointer);
            // the dispatcher reaches this clipboard, which joins every live selection (§3.5)
            clipboards().push_back(this);
        }

        // release the selection and the hidden window, which the display keeps (§3.5)
        ~X11Clipboard() override {
            // the connection is kept local, because the state is released before it is dropped (§3.5)
            xcb_connection_t* connection_pointer = m_connection != nullptr ? m_connection->connection() : nullptr;
            // a selection this clipboard still owns is released, which no later owner is revoked (§3.5)
            if (connection_pointer != nullptr && m_window != XCB_NONE) {
                if (selection_owner_is_us())
                    xcb_set_selection_owner(connection_pointer, XCB_NONE, m_atoms.clipboard, XCB_CURRENT_TIME);
                // the hidden window is destroyed, because the selection surface ends with it (§3.5)
                xcb_destroy_window(connection_pointer, m_window);
                // the requests are sent, which the server processes before the connection drops (§3.5)
                xcb_flush(connection_pointer);
            }
            // the stashed window events are released, because no later loop will dispatch them (§3.5)
            for (xcb_generic_event_t* event : m_pending)
                std::free(event);
            // the queue is emptied, which a later clipboard does not inherit (§3.5)
            m_pending.clear();
            // the clipboard leaves the registry, which no later event reaches it (§3.5)
            std::erase(clipboards(), this);
        }

        X11Clipboard(const X11Clipboard&) = delete;
        X11Clipboard& operator=(const X11Clipboard&) = delete;
        X11Clipboard(X11Clipboard&&) = delete;
        X11Clipboard& operator=(X11Clipboard&&) = delete;

        // override: replace what the selection carries with the text given, which is what a copy is (§3.5)
        void set_text(std::string_view text) override {
            // a clipboard without a connection or window cannot copy, which the drop reports (§3.5)
            if (!ready())
                return;
            // the connection is what every selection request rides (§3.5)
            xcb_connection_t* connection_pointer = m_connection->connection();
            // an empty copy releases the selection, which every requestor reads as no text (§3.5)
            if (text.empty()) {
                // the selection is disowned, which an empty copy clears even a foreign owner (§3.5)
                xcb_set_selection_owner(connection_pointer, XCB_NONE, m_atoms.clipboard, XCB_CURRENT_TIME);
                // the own record is cleared, because the text is gone (§3.5)
                m_own_text.clear();
                // the ownership ends with the text, which a later request sees (§3.5)
                m_owns = false;
                // an incremental reply is cancelled, because the data it served is gone (§3.5)
                m_replies.clear();
                // the requests are sent, which the server applies (§3.5)
                xcb_flush(connection_pointer);
                return;
            }
            // the text is kept as utf8, which the utf8 target hands over byte for byte (§3.5)
            m_own_text = std::string(text);
            // an incremental reply from the previous text is cancelled, because a copy replaces (§3.5)
            m_replies.clear();
            // the hidden window becomes the owner, which the server announces to requestors (§3.5)
            xcb_set_selection_owner(connection_pointer, m_window, m_atoms.clipboard, XCB_CURRENT_TIME);
            // the own record answers a paste without a round trip (§3.5)
            m_owns = true;
            // the requests are sent, which the server applies (§3.5)
            xcb_flush(connection_pointer);
        }

        // override: hand out the text the selection carries, which is empty when it carries none (§3.5)
        [[nodiscard]] std::string text() const override {
            // a clipboard without a connection or window carries nothing (§3.5)
            if (!ready())
                return {};
            // the own selection answers directly, which no requestor round trip is needed for (§3.5)
            if (m_owns)
                return m_own_text;
            // a selection with no owner carries no text, which the empty answer reports (§3.5)
            if (!has_foreign_owner())
                return {};
            // the utf8 target is preferred, because it preserves the text exactly (§3.5)
            if (request(m_atoms.utf8))
                return m_transfer.data;
            // the latin1 target is the first fallback, which the requestor converts to utf8 (§3.5)
            if (request(m_atoms.string))
                return latin1_to_utf8(m_transfer.data);
            // the legacy text target is the last fallback, which the requestor converts to utf8 (§3.5)
            if (request(m_atoms.text))
                return latin1_to_utf8(m_transfer.data);
            // a requestor that refused every text target carries nothing (§3.5)
            return {};
        }

        // override: report whether the selection carries text, which a paste checks first (§3.5)
        [[nodiscard]] bool has_text() const override {
            // a clipboard without a connection or window carries nothing (§3.5)
            if (!ready())
                return false;
            // the own selection carries the text a copy set, which no round trip is needed for (§3.5)
            if (m_owns)
                return !m_own_text.empty();
            // a selection with no owner carries no text, which false reports (§3.5)
            if (!has_foreign_owner())
                return false;
            // the owner is asked for its targets, which decides whether a text target exists (§3.5)
            return request(m_atoms.targets) && targets_contain_text();
        }

        // override: report whether the surface can reach a clipboard, which a caller checks before copying (§3.5)
        [[nodiscard]] bool ready() const override {
            // the connection and the hidden window are the whole answer (§3.5)
            return m_connection != nullptr && m_connection->connection() != nullptr && m_window != XCB_NONE;
        }

        // dispatch one event the selection owns, which reports whether it was handled (§3.5)
        [[nodiscard]] bool dispatch(xcb_generic_event_t* event) {
            // an empty event names no selection fact, which the caller keeps looking for (§3.5)
            if (event == nullptr)
                return false;
            // the high bit carries the synthetic flag, which every event type masks away (§3.5)
            const std::uint8_t type = event->response_type & 0x7Fu;
            switch (type) {
            case XCB_SELECTION_REQUEST: {
                // the request is read as the owner side, which a foreign requestor sends (§3.5)
                const auto* request = reinterpret_cast<xcb_selection_request_event_t*>(event);
                // an owner window other than ours belongs to another selection, which the window dispatcher reads (§3.5)
                if (request->owner != m_window)
                    return false;
                // the request is served, which writes the property and the notify (§3.5)
                serve_request(*request);
                return true;
            }
            case XCB_SELECTION_CLEAR: {
                // the clear names the owner that lost the selection, which ours alone handles (§3.5)
                const auto* clear = reinterpret_cast<xcb_selection_clear_event_t*>(event);
                // a clear for another owner belongs to another selection (§3.5)
                if (clear->owner != m_window)
                    return false;
                // the own record ends with the selection, which a newer owner replaced (§3.5)
                if (clear->selection == m_atoms.clipboard) {
                    // a clear our own release produced arrives after a later copy, which the server's owner decides (§3.5)
                    if (selection_owner_is_us())
                        return true;
                    // the ownership ends, which a later paste reads as foreign (§3.5)
                    m_owns = false;
                    // the text is gone with the ownership, which no stale record survives (§3.5)
                    m_own_text.clear();
                    // the incremental replies end with the selection, which no requestor keeps waiting on (§3.5)
                    m_replies.clear();
                }
                return true;
            }
            case XCB_SELECTION_NOTIFY: {
                // the notify answers a convert request, which our hidden window alone issues (§3.5)
                const auto* notify = reinterpret_cast<xcb_selection_notify_event_t*>(event);
                // a notify for another requestor belongs to another client (§3.5)
                if (notify->requestor != m_window)
                    return false;
                // the transfer state is advanced, which a paste reads (§3.5)
                on_selection_notify(*notify);
                return true;
            }
            case XCB_PROPERTY_NOTIFY: {
                // the property event names the window whose property changed (§3.5)
                const auto* notify = reinterpret_cast<xcb_property_notify_event_t*>(event);
                // our hidden window carries the requestor transfer, which the paste reads (§3.5)
                if (notify->window == m_window) {
                    // the transfer state is advanced, which the read continues through (§3.5)
                    on_property_notify(*notify);
                    return true;
                }
                // a serving reply is advanced when its requestor deletes the property (§3.5)
                for (std::size_t index = 0; index < m_replies.size(); index++) {
                    // a property of another reply belongs to another requestor (§3.5)
                    if (m_replies[index].requestor != notify->window || m_replies[index].property != notify->atom)
                        continue;
                    // a delete asks the owner to write the next chunk (§3.5)
                    if (notify->state == XCB_PROPERTY_DELETE)
                        write_incr_chunk(index);
                    return true;
                }
                return false;
            }
            default:
                return false;
            }
        }

        // dispatch the window events a blocking paste stashed, which the loop calls each iteration (§3.5)
        void drain() {
            // every stashed event is dispatched in the order it arrived, which keeps window input ordered (§3.5)
            while (!m_pending.empty()) {
                // the oldest event is taken first, which preserves the arrival order (§3.5)
                xcb_generic_event_t* event = m_pending.front();
                m_pending.pop_front();
                // the normal dispatcher routes the window event, which the clipboard already passed over (§3.5)
                dispatch_x11_event(event);
                // the event is released, because the stash was its last owner (§3.5)
                std::free(event);
            }
        }

    private:
        // one incremental reply the owner is serving, which the requestor advances through (§3.5)
        struct IncrReply
        {
            // the window whose property advances the transfer
            xcb_window_t requestor = XCB_NONE;

            // the property the requestor reads and deletes
            xcb_atom_t property = XCB_NONE;

            // the target the chunks carry
            xcb_atom_t target = XCB_NONE;

            // the bytes left to write
            std::string data;

            // how many bytes were written
            std::size_t offset = 0;
        };

        // the requestor transfer a paste waits on, which the selection notify and properties advance (§3.5)
        struct Transfer
        {
            // whether a request is in flight, which a late event must not alter
            bool active = false;

            // whether the property has arrived in full
            bool complete = false;

            // whether the owner refused the request
            bool refused = false;

            // whether the property announced an incremental transfer
            bool incr = false;

            // the target the request named, which the notify echoes
            xcb_atom_t target = XCB_NONE;

            // the property the request reads
            xcb_atom_t property = XCB_NONE;

            // the bytes the property carried
            std::string data;
        };

        // hand out the window that owns the selection, which none names as absent (§3.5)
        [[nodiscard]] xcb_window_t selection_owner() const {
            // the owner is asked synchronously, because the selection atom carries one answer (§3.5)
            const xcb_get_selection_owner_cookie_t cookie = xcb_get_selection_owner(m_connection->connection(), m_atoms.clipboard);
            // the reply carries the owner, which a refused request leaves absent (§3.5)
            xcb_get_selection_owner_reply_t* reply = xcb_get_selection_owner_reply(m_connection->connection(), cookie, nullptr);
            // a request the server refused names no owner, which none reports (§3.5)
            if (reply == nullptr)
                return XCB_NONE;
            // the owner is read before the reply is released (§3.5)
            const xcb_window_t owner = reply->owner;
            // the reply is released, because the owner is the only fact it carried (§3.5)
            std::free(reply);
            return owner;
        }

        // report whether this clipboard still owns the selection, which a stale clear must not revoke (§3.5)
        [[nodiscard]] bool selection_owner_is_us() const { return selection_owner() == m_window; }

        // report whether another client owns the selection, which a foreign paste reads (§3.5)
        [[nodiscard]] bool has_foreign_owner() const {
            // the queried owner decides, because only a window beside ours is foreign (§3.5)
            const xcb_window_t owner = selection_owner();
            // an absent or own owner is not foreign, which the caller handles (§3.5)
            return owner != XCB_NONE && owner != m_window;
        }

        // ask the owner for one target, which fills the transfer state (§3.5)
        [[nodiscard]] bool request(xcb_atom_t target) const {
            // a clipboard without a window cannot issue a request (§3.5)
            if (!ready())
                return false;
            // the previous transfer ends, because one request is in flight at a time (§3.5)
            m_transfer = Transfer{};
            // the request names the target and the property, which the notify echoes (§3.5)
            m_transfer.target = target;
            m_transfer.property = m_atoms.property;
            // the request is in flight, which a late event must not complete (§3.5)
            m_transfer.active = true;
            // a value left by an earlier transfer is deleted, which the new reply overwrites (§3.5)
            xcb_delete_property(m_connection->connection(), m_window, m_atoms.property);
            // the conversion is asked for, which the owner answers with the property and a notify (§3.5)
            xcb_convert_selection(m_connection->connection(), m_window, m_atoms.clipboard, target, m_atoms.property, XCB_CURRENT_TIME);
            // the requests are sent, which the owner answers (§3.5)
            xcb_flush(m_connection->connection());
            // the reply is waited for, which the bounded pump carries (§3.5)
            return wait_transfer();
        }

        // wait for the current request to complete, which stashes every other window event (§3.5)
        [[nodiscard]] bool wait_transfer() const {
            // the deadline bounds the wait, which a hung owner must not outlive (§3.5)
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(TRANSFER_TIMEOUT_MS);
            // the loop runs until the transfer settles or the deadline passes (§3.5)
            while (m_transfer.active && !m_transfer.complete && !m_transfer.refused && std::chrono::steady_clock::now() < deadline) {
                // every event that already arrived is read once, which the selection event needs (§3.5)
                while (xcb_generic_event_t* event = xcb_poll_for_event(m_connection->connection())) {
                    // a clipboard event advances the transfer or serves a requestor (§3.5)
                    if (dispatch_clipboard_event(event)) {
                        // the event is released, because the dispatcher owned it (§3.5)
                        std::free(event);
                        // a settled transfer leaves the rest of the queue to the main loop (§3.5)
                        if (!m_transfer.active || m_transfer.complete || m_transfer.refused)
                            break;
                        continue;
                    }
                    // a window event is stashed, because the main loop dispatches it after the paste (§3.5)
                    m_pending.push_back(event);
                }
                // a settled transfer leaves the wait, which the caller reads (§3.5)
                if (!m_transfer.active || m_transfer.complete || m_transfer.refused)
                    break;
                // the display is waited on briefly, which the next slice of events arrives within (§3.5)
                pollfd display = {xcb_get_file_descriptor(m_connection->connection()), POLLIN, 0};
                const int ready = poll(&display, 1, TRANSFER_SLICE_MS);
                // a poll failure of the permanent kind ends the wait, which the empty answer reports (§3.5)
                if (ready < 0 && errno != EINTR)
                    break;
            }
            // an unsettled transfer is abandoned, which no later event may revive (§3.5)
            if (!m_transfer.complete) {
                // the property is deleted, because no requestor keeps a stale value (§3.5)
                xcb_delete_property(m_connection->connection(), m_window, m_atoms.property);
                // the refusal is reported, which the caller reads as no text (§3.5)
                m_transfer.refused = true;
            }
            // the flight ends, which a late event no longer advances (§3.5)
            m_transfer.active = false;
            // the completed answer is what the caller reads from the transfer (§3.5)
            return m_transfer.complete;
        }

        // report whether the target list carries one of the text targets (§3.5)
        [[nodiscard]] bool targets_contain_text() const {
            // the atoms are 32 bit values, which the property carries in host order (§3.5)
            for (std::size_t index = 0; index + sizeof(std::uint32_t) <= m_transfer.data.size(); index += sizeof(std::uint32_t)) {
                // the atom is copied out, because the string is not aligned for a cast (§3.5)
                std::uint32_t atom = 0;
                std::memcpy(&atom, m_transfer.data.data() + index, sizeof(atom));
                // any text target makes the selection pasteable (§3.5)
                if (atom == m_atoms.utf8 || atom == m_atoms.string || atom == m_atoms.text)
                    return true;
            }
            // a target list without text carries nothing a paste can read (§3.5)
            return false;
        }

        // advance the requestor transfer from the selection notify, which starts a normal or incr read (§3.5)
        void on_selection_notify(const xcb_selection_notify_event_t& notify) {
            // a notify outside the active request belongs to a transfer that ended (§3.5)
            if (!m_transfer.active)
                return;
            // a notify for another selection or target belongs to another request (§3.5)
            if (notify.selection != m_atoms.clipboard || notify.target != m_transfer.target)
                return;
            // a refused request carries no property, which the caller reads as no text (§3.5)
            if (notify.property == XCB_NONE) {
                m_transfer.refused = true;
                return;
            }
            // a property other than the request's belongs to another request (§3.5)
            if (notify.property != m_transfer.property)
                return;
            // the property type and size are read first, which decides whether the transfer is incremental (§3.5)
            const xcb_get_property_cookie_t type_cookie = xcb_get_property(m_connection->connection(), 0, m_window, m_transfer.property, XCB_GET_PROPERTY_TYPE_ANY, 0, 0);
            // the reply carries the type and the remaining byte count (§3.5)
            xcb_get_property_reply_t* type_reply = xcb_get_property_reply(m_connection->connection(), type_cookie, nullptr);
            // a property that vanished between the notify and the read is refused (§3.5)
            if (type_reply == nullptr) {
                m_transfer.refused = true;
                return;
            }
            // the type names the incremental handshake, which the chunks follow (§3.5)
            const xcb_atom_t type = type_reply->type;
            // the full property size is the remaining count at offset zero (§3.5)
            const std::uint32_t bytes_after = type_reply->bytes_after;
            // the type reply is released, because the full read follows (§3.5)
            std::free(type_reply);
            // an incremental property starts the chunked read, which the property events advance (§3.5)
            if (type == m_atoms.incr) {
                // the initial property is deleted, which asks the owner to write the first chunk (§3.5)
                xcb_delete_property(m_connection->connection(), m_window, m_transfer.property);
                // the marker records the chunked read, which the property events follow (§3.5)
                m_transfer.incr = true;
                // the requests are sent, which the owner answers (§3.5)
                xcb_flush(m_connection->connection());
                return;
            }
            // the whole property is read next, which the notify announced (§3.5)
            const std::uint32_t units = (bytes_after + 3) / 4 + 1;
            // the property is read with its own type, which the caller decodes (§3.5)
            const xcb_get_property_cookie_t data_cookie = xcb_get_property(m_connection->connection(), 0, m_window, m_transfer.property, type, 0, units);
            // the reply carries the bytes, which the transfer keeps (§3.5)
            xcb_get_property_reply_t* data_reply = xcb_get_property_reply(m_connection->connection(), data_cookie, nullptr);
            // a property that vanished between the reads is refused (§3.5)
            if (data_reply == nullptr) {
                m_transfer.refused = true;
                return;
            }
            // the value length is the byte count the property carried (§3.5)
            const int length = xcb_get_property_value_length(data_reply);
            // the bytes are appended, because the property owns its own memory (§3.5)
            const void* value = xcb_get_property_value(data_reply);
            // a property with no bytes leaves the transfer empty, which a zero length answer is (§3.5)
            if (length > 0 && value != nullptr)
                m_transfer.data.assign(static_cast<const char*>(value), static_cast<std::size_t>(length));
            else
                m_transfer.data.clear();
            // the reply is released, because the bytes were copied (§3.5)
            std::free(data_reply);
            // the property is deleted, which no stale value survives (§3.5)
            xcb_delete_property(m_connection->connection(), m_window, m_transfer.property);
            // the requests are sent, which the server applies (§3.5)
            xcb_flush(m_connection->connection());
            // the transfer is complete, which the caller reads (§3.5)
            m_transfer.complete = true;
        }

        // advance the requestor transfer from one property chunk, which the incremental read appends (§3.5)
        void on_property_notify(const xcb_property_notify_event_t& notify) {
            // a property outside the active transfer belongs to a serving reply or a stale request (§3.5)
            if (!m_transfer.active || !m_transfer.incr || notify.atom != m_transfer.property)
                return;
            // a delete is the requestor's own, which no chunk follows (§3.5)
            if (notify.state != XCB_PROPERTY_NEW_VALUE)
                return;
            // the property type and size are read first, which a zero length chunk ends (§3.5)
            const xcb_get_property_cookie_t type_cookie = xcb_get_property(m_connection->connection(), 0, m_window, m_transfer.property, XCB_GET_PROPERTY_TYPE_ANY, 0, 0);
            // the reply carries the type and the remaining byte count (§3.5)
            xcb_get_property_reply_t* type_reply = xcb_get_property_reply(m_connection->connection(), type_cookie, nullptr);
            // a property that vanished before the read ends the transfer (§3.5)
            if (type_reply == nullptr) {
                m_transfer.refused = true;
                return;
            }
            // the type names the chunk, which the following read carries (§3.5)
            const xcb_atom_t type = type_reply->type;
            // the full chunk size is the remaining count at offset zero (§3.5)
            const std::uint32_t bytes_after = type_reply->bytes_after;
            // the type reply is released, because the chunk read follows (§3.5)
            std::free(type_reply);
            // a zero length property ends the incremental transfer (§3.5)
            if (bytes_after == 0) {
                // the empty property is deleted, which the owner can finish (§3.5)
                xcb_delete_property(m_connection->connection(), m_window, m_transfer.property);
                // the requests are sent, which the owner applies (§3.5)
                xcb_flush(m_connection->connection());
                // the transfer is complete, which the caller reads (§3.5)
                m_transfer.complete = true;
                return;
            }
            // the chunk is read with its own type, which the caller appends (§3.5)
            const std::uint32_t units = (bytes_after + 3) / 4 + 1;
            // the property read carries the chunk, which the transfer accumulates (§3.5)
            const xcb_get_property_cookie_t data_cookie = xcb_get_property(m_connection->connection(), 0, m_window, m_transfer.property, type, 0, units);
            // the reply carries the chunk bytes (§3.5)
            xcb_get_property_reply_t* data_reply = xcb_get_property_reply(m_connection->connection(), data_cookie, nullptr);
            // a property that vanished before the read ends the transfer (§3.5)
            if (data_reply == nullptr) {
                m_transfer.refused = true;
                return;
            }
            // the value length is the chunk byte count (§3.5)
            const int length = xcb_get_property_value_length(data_reply);
            // the chunk is appended, which the final text joins (§3.5)
            const void* value = xcb_get_property_value(data_reply);
            // a chunk with no bytes appends nothing, which the next property event follows (§3.5)
            if (length > 0 && value != nullptr)
                m_transfer.data.append(static_cast<const char*>(value), static_cast<std::size_t>(length));
            // the reply is released, because the bytes were copied (§3.5)
            std::free(data_reply);
            // the property is deleted, which the owner writes the next chunk after (§3.5)
            xcb_delete_property(m_connection->connection(), m_window, m_transfer.property);
            // the requests are sent, which the owner answers (§3.5)
            xcb_flush(m_connection->connection());
        }

        // serve one selection request, which writes the target and answers with a notify (§3.5)
        void serve_request(const xcb_selection_request_event_t& request) {
            // another selection is not ours, which no answer belongs to (§3.5)
            if (request.selection != m_atoms.clipboard || request.requestor == XCB_NONE)
                return;
            // a request with no property names the target property, which ICCCM allows (§3.5)
            const xcb_atom_t property = request.property != XCB_NONE ? request.property : request.target;
            // the target list is written as atoms, which a requestor reads first (§3.5)
            if (request.target == m_atoms.targets) {
                // the text targets are listed once, which every requestor reads (§3.5)
                const std::uint32_t atoms[] = {m_atoms.targets, m_atoms.utf8, m_atoms.string, m_atoms.text};
                // the atoms are written as 32 bit values, which the target list carries (§3.5)
                xcb_change_property(m_connection->connection(), XCB_PROP_MODE_REPLACE, request.requestor, property, XCB_ATOM_ATOM, 32, 4, atoms);
                // the requestor is told which property carries the list (§3.5)
                send_notify(request, property);
                return;
            }
            // the target is encoded as the bytes its flavour carries (§3.5)
            std::string data;
            // the utf8 target hands the own text over byte for byte (§3.5)
            if (request.target == m_atoms.utf8)
                data = m_own_text;
            else if (request.target == m_atoms.string || request.target == m_atoms.text)
                // the latin1 targets convert the text, which no mojibake follows (§3.5)
                data = utf8_to_latin1(m_own_text);
            else {
                // an unsupported target is refused, which the requestor reads as no text (§3.5)
                send_notify(request, XCB_NONE);
                return;
            }
            // a large payload uses the incremental handshake, which no property truncates (§3.5)
            if (data.size() > INCR_THRESHOLD) {
                // the reply is started, which the requestor advances through (§3.5)
                start_incr(request, property, std::move(data));
                return;
            }
            // the short payload is written in one property, which the requestor reads (§3.5)
            xcb_change_property(m_connection->connection(), XCB_PROP_MODE_REPLACE, request.requestor, property, request.target, 8, static_cast<std::uint32_t>(data.size()), data.data());
            // the requestor is told which property carries the text (§3.5)
            send_notify(request, property);
        }

        // send the selection notify a requestor waits on, which names the property or a refusal (§3.5)
        void send_notify(const xcb_selection_request_event_t& request, xcb_atom_t property) const {
            // the event echoes the request, which the requestor matches it by (§3.5)
            xcb_selection_notify_event_t notify{};
            // the type is the notify the requestor waits for (§3.5)
            notify.response_type = XCB_SELECTION_NOTIFY;
            // the time is the request's, which ICCCM carries through (§3.5)
            notify.time = request.time;
            // the requestor is the window that asked (§3.5)
            notify.requestor = request.requestor;
            // the selection is the one the request named (§3.5)
            notify.selection = request.selection;
            // the target is the one the request named (§3.5)
            notify.target = request.target;
            // the property is the one that carries the data, or none for a refusal (§3.5)
            notify.property = property;
            // the notify is sent to the requestor, which owns the window (§3.5)
            xcb_send_event(m_connection->connection(), 0, request.requestor, 0, reinterpret_cast<const char*>(&notify));
            // the requests are sent, which the requestor reads (§3.5)
            xcb_flush(m_connection->connection());
        }

        // start one incremental reply, which the requestor's deletes advance (§3.5)
        void start_incr(const xcb_selection_request_event_t& request, xcb_atom_t property, std::string data) {
            // the reply is recorded before the first property, because the delete may follow at once (§3.5)
            IncrReply reply;
            // the requestor names the window whose property advances the transfer (§3.5)
            reply.requestor = request.requestor;
            // the property is the one the request named (§3.5)
            reply.property = property;
            // the target names the type every chunk carries (§3.5)
            reply.target = request.target;
            // the bytes are kept, which the chunks walk (§3.5)
            reply.data = std::move(data);
            // the reply joins the active set, which a later delete reaches (§3.5)
            m_replies.push_back(std::move(reply));
            // the total size is the value ICCCM writes on the initial property (§3.5)
            const std::uint32_t total = static_cast<std::uint32_t>(m_replies.back().data.size());
            // the initial property names the incremental handshake, which the requestor deletes (§3.5)
            xcb_change_property(m_connection->connection(), XCB_PROP_MODE_REPLACE, request.requestor, property, m_atoms.incr, 32, 1, &total);
            // the property changes on the requestor are selected, which every delete arrives through (§3.5)
            const std::uint32_t mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
            // the mask is set for this client, which no other client's selection is overwritten with (§3.5)
            xcb_change_window_attributes(m_connection->connection(), request.requestor, XCB_CW_EVENT_MASK, &mask);
            // the requestor is told which property starts the handshake (§3.5)
            send_notify(request, property);
        }

        // write the next incremental chunk, which the requestor's delete asked for (§3.5)
        void write_incr_chunk(std::size_t index) {
            // the reply is read by index, because the vector may erase it below (§3.5)
            IncrReply& reply = m_replies[index];
            // a transfer with no bytes left ends with a zero length property (§3.5)
            if (reply.offset >= reply.data.size()) {
                // the empty property ends the handshake, which the requestor reads as the end (§3.5)
                xcb_change_property(m_connection->connection(), XCB_PROP_MODE_REPLACE, reply.requestor, reply.property, reply.target, 8, 0, nullptr);
                // the requests are sent, which the requestor reads (§3.5)
                xcb_flush(m_connection->connection());
                // the reply is dropped, because no chunk follows the end (§3.5)
                m_replies.erase(m_replies.begin() + static_cast<std::ptrdiff_t>(index));
                return;
            }
            // the chunk is the next bounded span, which the property carries (§3.5)
            const std::size_t count = std::min(INCR_CHUNK, reply.data.size() - reply.offset);
            // the chunk is written as the target bytes, which the requestor appends (§3.5)
            xcb_change_property(m_connection->connection(), XCB_PROP_MODE_REPLACE, reply.requestor, reply.property, reply.target, 8, static_cast<std::uint32_t>(count), reply.data.data() + reply.offset);
            // the offset advances by the chunk, which the next delete continues after (§3.5)
            reply.offset += count;
            // the requests are sent, which the requestor reads (§3.5)
            xcb_flush(m_connection->connection());
        }

        // the connection and hidden window every selection request rides (§3.5)
        std::shared_ptr<X11Connection> m_connection;

        // the hidden window that owns the selection and carries the properties (§3.5)
        xcb_window_t m_window = XCB_NONE;

        // the atoms the selection exchanges (§3.5)
        Atoms m_atoms;

        // whether this clipboard currently owns the selection (§3.5)
        bool m_owns = false;

        // the text this clipboard last copied, which its own record answers (§3.5)
        std::string m_own_text;

        // the window events a blocking paste stashed, which the loop drains next (§3.5)
        mutable std::deque<xcb_generic_event_t*> m_pending;

        // the requestor transfer a paste waits on, which the events advance (§3.5)
        mutable Transfer m_transfer;

        // the incremental replies the owner is serving, which the requestors advance (§3.5)
        std::vector<IncrReply> m_replies;
    };

    bool dispatch_clipboard_event(xcb_generic_event_t* event) {
        // every live clipboard is offered the event, the newest first, because each owns its own hidden window (§3.5)
        for (auto clipboard = clipboards().rbegin(); clipboard != clipboards().rend(); ++clipboard) {
            // the clipboard that owns the event reports that it handled it (§3.5)
            if ((*clipboard)->dispatch(event))
                return true;
        }
        // no live clipboard owns the event, which the window dispatcher reads (§3.5)
        return false;
    }

    void drain_clipboard_pending_events() {
        // every live clipboard drains its own stash, each in the order it arrived (§3.5)
        for (X11Clipboard* clipboard : clipboards())
            clipboard->drain();
    }

    void install_x11_clipboard() {
        // the clipboard connects on first use, so loading the adapter stays free of a display roundtrip (§3.5)
        set_clipboard_factory([] {
            // the connection is shared with the windows and the loop, which one display carries (§3.5)
            const std::shared_ptr<X11Connection> connection = X11Connection::connect(std::string_view());
            // a display that is unreachable leaves no clipboard, which the factory reports (§3.5)
            if (connection == nullptr)
                return std::unique_ptr<Clipboard>();
            // the factory builds the selection surface, so linking the adapter is the selection (§3.5, AD-16)
            return std::unique_ptr<Clipboard>(new X11Clipboard(connection));
        });
    }
} // namespace albor::x11
