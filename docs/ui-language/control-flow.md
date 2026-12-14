# Control flow

Two forms express presence, and they are not interchangeable — plus one form builds rows over
a collection.

## `if`: conditional instantiation

```text
Column {
    if show_details {
        Column {
            Label { text: detail_text; }
            Button { text: @tr("Hide"); on_clicked: { show_details = false; } }
        }
    }
}
```

`if condition { ... }` instantiates the elements inside **only while the condition holds**.
A non-present element occupies no layout, and it rebuilds from scratch when it reappears —
its identity, its bindings and its state start over.

That makes `if` the right tool for a mutually exclusive pair where only one alternative is
ever valid: a loading spinner or the content, a success panel or an error panel. A conditional
is not a root element: the body it instantiates needs a container to hang from.

## `visible`: hide in place

```text
Label { text: status_text; visible: armed; }
```

`visible` is a property every element carries. While `false`, the element stays **in the
tree** — its identity, bindings and state intact — and is skipped by layout and drawing.
Show it again and everything is exactly as it was: what the user typed survives, no
re-initialisation fires, and focus traversal skips it only while it is hidden.

That makes `visible` the right tool for a tabbed surface, a collapsible section or a
toolbar that dimly disables — anything whose state must survive being switched away from.

| | `if` | `visible` |
| --- | --- | --- |
| element exists while hidden | no | yes |
| state survives re-showing | no | yes |
| occupies layout while hidden | no | no |
| rebuild cost on re-show | full | none |
| best for | alternatives that never coexist | panels that come back |

## `Repeat`: rows over a collection

```text
in property<vector<TaskRecord>> tasks;  // a manifest record with a `key` field

Column {
    Repeat(task in tasks) {
        Label { text: task.title; }
    }
}
```

A row must be a manifest record whose `key` field is its identity; scalar rows and records
declared in `.ui` are refused (`E0503`). `Repeat(item in collection)` instantiates its body
once per element. The item name binds the current element; the body is ordinary markup and may
be any size. A `Repeat` is not a root element: the rows it builds need a container to hang
from. An optional second name is the row index:

```text
Repeat(item in items, index) {
    Label { text: string(index) + ": " + item; }
}
```

A record row may carry its own collection fields, which the body reads like any other field.
An option card can therefore give every row its own choices:

```text
in property<vector<OptionRow>> options;  // a manifest record with a `key` field

Repeat(option in options) {
    ComboBox { items: option.choices; }
}
```

Inside the body the item name shadows outer names of the same spelling, exactly as a signal
parameter does ([Expressions and bindings](expressions.md#names)).

A content-only rewrite of the source updates the rows where they stand: a row whose key is still
present keeps its node and its editing state, so a field inside it keeps focus, caret, selection
and scroll while `on_changed` writes the collection back. A reorder moves the row rather than
rebuilding it. A row whose key leaves the collection is removed, and its state goes with it.

### Virtualized scrolling

A `Repeat` placed directly inside a [ScrollView](../components/scroll-view.md), with the
view's `row_height` set, builds only the rows the viewport plus its overscan needs:

```text
inout property<vector<Task>> tasks;
inout property<float> line_height;

ScrollView {
    viewport_width: 240px;
    viewport_height: 160px;
    row_height: line_height;
    overscan: 40px;
    scrollbar: Scrollbar.on;

    Repeat(task in tasks) {
        Label { text: task.title; }
    }
}
```

Rows scroll by offset; only the visible window plus the overscan band is instantiated. A
record may declare its identity with a field named `key`, which is what a row is keyed by —
the identity a background update correlates against ([Native components](../concepts/native-components.md#records)).
A row that stays inside the window keeps its node and editing state across a source change and a
scroll; only a row that leaves the window is torn down.

A `Repeat` inside a [ListBox](../components/list-box.md) virtualizes the same way — the
list's `row_height` is the pitch, and the list carries the selection and the keyboard
navigation over the window it builds.

Mutate the underlying collection from a handler with the closed method set
([Built-in methods](handlers.md#built-in-methods)); the rows follow.

A handler written inside the `Repeat` body cannot read the item or index, because it is one
callback shared by every row; pass the value through a signal instead.

A `ContextMenu` on a field inside a `Repeat` is installed on that field, but the menu builder opens
after the row was built: its rows cannot read the outer item or index (E0444). `if` and `Repeat`
inside the declaration itself are rejected in the first cut (E0442).
