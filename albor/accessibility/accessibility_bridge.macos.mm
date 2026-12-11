#include "albor/accessibility/accessibility_platform.h"

// the application kit accessibility protocol is the macos side of the bridge (§10.2, AD-16)
#import <AppKit/AppKit.h>

#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "albor/semantics/semantic_action.h"

// the element class is named ahead, because a publication holds one before the interface is declared (§10.2)
@class AlborAccessibilityElement;

namespace
{
    // the role the application kit announces for a semantic role, which the bridge maps one to one (§10.2)
    NSAccessibilityRole native_role(albor::SemanticRole role) {
        // a switch covers every role, because the two enumerations are meant to correspond (§10.1, §10.2)
        switch (role) {
        case albor::SemanticRole::None:
            return NSAccessibilityUnknownRole;
        case albor::SemanticRole::Button:
            return NSAccessibilityButtonRole;
        case albor::SemanticRole::Checkbox:
            return NSAccessibilityCheckBoxRole;
        case albor::SemanticRole::Heading:
        case albor::SemanticRole::Label:
            return NSAccessibilityStaticTextRole;
        case albor::SemanticRole::Slider:
            return NSAccessibilitySliderRole;
        case albor::SemanticRole::ProgressBar:
            return NSAccessibilityProgressIndicatorRole;
        case albor::SemanticRole::TabView:
            return NSAccessibilityTabGroupRole;
        case albor::SemanticRole::TabItem:
            return NSAccessibilityRadioButtonRole;
        case albor::SemanticRole::RadioGroup:
            return NSAccessibilityRadioGroupRole;
        case albor::SemanticRole::RadioButton:
            return NSAccessibilityRadioButtonRole;
        case albor::SemanticRole::NumericStepper:
            return NSAccessibilityIncrementorRole;
        case albor::SemanticRole::ScrollView:
            return NSAccessibilityScrollAreaRole;
        case albor::SemanticRole::List:
            return NSAccessibilityListRole;
        case albor::SemanticRole::MenuItem:
            return NSAccessibilityMenuItemRole;
        case albor::SemanticRole::Menu:
            return NSAccessibilityMenuRole;
        case albor::SemanticRole::MenuBar:
            return NSAccessibilityMenuBarRole;
        case albor::SemanticRole::ComboBox:
            return NSAccessibilityComboBoxRole;
        case albor::SemanticRole::Canvas:
        case albor::SemanticRole::Group:
        case albor::SemanticRole::ListItem:
            return NSAccessibilityGroupRole;
        case albor::SemanticRole::TextField:
            return NSAccessibilityTextFieldRole;
        case albor::SemanticRole::Image:
            return NSAccessibilityImageRole;
        case albor::SemanticRole::Window:
            return NSAccessibilityWindowRole;
        }
        // a role outside the enumeration announces nothing, which is the quiet default (§10.2)
        return NSAccessibilityUnknownRole;
    }

    // one published semantic node, which an application kit element reads rather than copies (§10.2)
    struct Published
    {
        // the semantic node itself, which the bridge owns so no pointer can dangle (§10.2)
        albor::SemanticNode node;

        // the index the node took in the published tree, which is how its children are found (§10.2)
        std::size_t index = 0;

        // the element assistive technology holds, which the bridge owns (§10.2)
        AlborAccessibilityElement* element = nil;
    };

    // hand out the elements published as the children of one, which is what the hierarchy query answers (§10.2)
    NSArray* child_elements_of(const std::vector<Published>& published, const albor::SemanticTree& tree, std::size_t index) {
        // the children are collected in tree order, which is the order a reader announces them (§10.2)
        NSMutableArray* children = [NSMutableArray array];
        // the flat tree carries the shape in its parent links, so every node is scanned (§10.1)
        for (std::size_t child : tree.children_of(index)) {
            // a child that was not published has no element, which the tree never produces for a child it linked (§10.2)
            if (child < published.size())
                [children addObject:published[child].element];
        }
        return children;
    }

    // collect the nodes without a parent, which are the roots the window announces (§10.2)
    std::vector<std::size_t> root_indices(const albor::SemanticTree& tree) {
        std::vector<std::size_t> roots;
        for (std::size_t index = 0; index < tree.size(); index++)
            if (tree.parent_of(index) == albor::SemanticTree::NO_PARENT)
                roots.push_back(index);
        return roots;
    }

    // hand out the elements a node selected among its children, which a selection container announces (§10.2)
    NSArray* selected_child_elements_of(const std::vector<Published>& published, const albor::SemanticTree& tree, std::size_t index) {
        // the chosen children are collected in tree order, which is the order a reader announces them (§10.2)
        NSMutableArray* children = [NSMutableArray array];
        // the flat tree carries the shape in its parent links, so every child is scanned (§10.1)
        for (std::size_t child : tree.children_of(index)) {
            // a child that was not published carries no element and no state, which the quiet default skips (§10.2)
            if (child >= published.size())
                continue;
            // only a child the tree marked selected belongs to the selection, which the container reports (§10.1)
            if (published[child].node.selected())
                [children addObject:published[child].element];
        }
        return children;
    }

} // namespace

// the bridge an element asks for its children, which is how a hierarchy is answered (§10.2)
@protocol AlborAccessibilityOwner <NSObject>
// hand out the elements published as the children of one, which is what the protocol asks for (§10.2)
- (NSArray*)child_elements_of_index:(std::size_t)index;
// hand out the elements one node selected among its children, which a selection container announces (§10.2)
- (NSArray*)selected_child_elements_of_index:(std::size_t)index;
@end

// the work that answers a child query, which the bridge installs as a block (§10.2)
typedef NSArray* (^AlborAccessibilityChildren)(std::size_t);

// the work that answers a selection query, which the bridge installs as a block (§10.2)
typedef NSArray* (^AlborAccessibilitySelectedChildren)(std::size_t);

// the object that conforms to the protocol on the bridge's behalf, which objective c requires (§10.2)
@interface AlborAccessibilityBridge : NSObject <AlborAccessibilityOwner>
// the work that answers a child query, which the bridge installs once (§10.2)
@property(nonatomic, copy) AlborAccessibilityChildren children_provider;
// the work that answers a selection query, which the bridge installs once (§10.2)
@property(nonatomic, copy) AlborAccessibilitySelectedChildren selected_children_provider;
@end

@implementation AlborAccessibilityBridge
// override: the answer is the installed work, which is the only place the hierarchy lives (§10.2)
- (NSArray*)child_elements_of_index:(std::size_t)index {
    // a bridge with no work has no children, which is the quiet default (§10.2)
    return self.children_provider == nil ? nil : self.children_provider(index);
}

// override: the answer is the installed work, which is the only place the selection lives (§10.2)
- (NSArray*)selected_child_elements_of_index:(std::size_t)index {
    // a bridge with no work has no selection, which the quiet default states (§10.2)
    return self.selected_children_provider == nil ? nil : self.selected_children_provider(index);
}
@end

// one application kit element per semantic node, which is the unit assistive technology reads (§10.2)
@interface AlborAccessibilityElement : NSAccessibilityElement
// the bridge that published this element, which is where the hierarchy is answered from (§10.2)
@property(nonatomic, weak) id<AlborAccessibilityOwner> owner;
// the publication this element reads, which the protocol does not define a property for (§10.2)
@property(nonatomic, assign) const void* publication;
@end

@implementation AlborAccessibilityElement
// override: the role comes from the semantic node, which is the single source of truth (§10.1, §10.2)
- (NSAccessibilityRole)accessibilityRole {
    // the publication this element names is the one the bridge assigned (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // an element with no publication announces nothing, which is the quiet default (§10.2)
    return published == nullptr ? NSAccessibilityUnknownRole : native_role(published->node.role());
}

// override: the label is the accessible name, which is what a screen reader speaks (§10.1)
- (NSString*)accessibilityLabel {
    // the publication this element names is the one the bridge assigned (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // a node with no name has no label, which assistive technology reads as empty (§10.2)
    return published == nullptr ? nil : [NSString stringWithUTF8String:published->node.name().c_str()];
}

// override: the help text is the accessible description, which a tooltip supplies (§8.3, §10.1)
- (NSString*)accessibilityHelp {
    // the publication this element names is the one the bridge assigned (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // a node with no description has no help text, which assistive technology reads as absent (§10.2)
    if (published == nullptr || published->node.description().empty())
        return nil;
    // the description is author supplied text, which crosses as it was written (§10.1)
    return [NSString stringWithUTF8String:published->node.description().c_str()];
}

// override: the enabled flag is the disabled state read backwards, because the two disagree (§10.1)
- (BOOL)isAccessibilityEnabled {
    // the publication this element names is the one the bridge assigned (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // a node with no state is enabled, which is the quiet default (§10.2)
    return published == nullptr ? YES : !published->node.disabled();
}

// override: the focused flag is the state assistive technology reads (§10.1)
- (BOOL)isAccessibilityFocused {
    // the publication this element names is the one the bridge assigned (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // a node with no state is not focused, which is the quiet default (§10.2)
    return published == nullptr ? NO : published->node.focused();
}

// override: the selected flag is the state a list announces for its chosen row (§10.1)
- (BOOL)isAccessibilitySelected {
    // the publication this element names is the one the bridge assigned (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // a node with no state is not selected, which is the quiet default (§10.2)
    return published == nullptr ? NO : published->node.selected();
}

// override: report whether the value is writable, which an editable field and a range control accept (§10.2)
- (BOOL)accessibilityIsValueAttributeSettable {
    // the publication this element names is the one the bridge assigned (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // an element with no publication writes nothing, which is the quiet default (§10.2)
    if (published == nullptr)
        return NO;
    // an editable field accepts the text a reader writes, which is the value write of §10.2
    if (published->node.has_value_action())
        return published->node.disabled() || published->node.read_only() ? NO : YES;
    // only a role the portable table names as incrementable carries a range a reader may write (§10.2)
    return published->node.has_range() && !published->node.disabled() && albor::role_supports_action(published->node.role(), albor::SemanticActionKind::Increment);
}

// override: answer the generic settable query, which application kit routes the value attribute through (§10.2)
- (BOOL)accessibilityIsAttributeSettable:(NSString*)attribute {
    // the value attribute is the one a range control writes, which the specific query answers (§10.2)
    if ([attribute isEqualToString:NSAccessibilityValueAttribute])
        return [self accessibilityIsValueAttributeSettable];
    // every other attribute keeps the inherited answer, because the bridge writes nothing else (§10.2)
    return [super accessibilityIsAttributeSettable:attribute];
}

// override: write the bounded number a slider or stepper carries, or the text an editable field edits (§10.2)
- (void)setAccessibilityValue:(id)value {
    // the publication this element names is the one the bridge assigned (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // an element with no publication writes nothing, which is the quiet default (§10.2)
    if (published == nullptr)
        return;
    // a text value is the editable field's write, which the bridge hands to the control's own edit path (§10.2)
    if (published->node.has_value_action() && [value isKindOfClass:[NSString class]]) {
        const char* text = [(NSString*)value UTF8String];
        (void)published->node.write_value(text != nullptr ? text : "");
        return;
    }
    // a non number has no position in the range, so it is ignored rather than coerced (§10.2)
    if (![value isKindOfClass:[NSNumber class]])
        return;
    // the node clamps the target and refuses it while disabled, which is the one range write rule (§10.2)
    (void)published->node.set_range_value([(NSNumber*)value doubleValue]);
}

// override: the value of a checkable, editable or incrementable node, which the protocol reads untyped (§10.1)
- (id)accessibilityValue {
    // the publication this element names is the one the bridge assigned (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // an element with no publication carries no value, which is the quiet default (§10.2)
    if (published == nullptr)
        return nil;
    // a menu row announces its accelerator as the value, which is the text a reader speaks beside the name (§10.1, §18.5)
    if (published->node.role() == albor::SemanticRole::MenuItem)
        return [NSString stringWithUTF8String:published->node.value().c_str()];
    // an editable node or a combo box announces its text, because that is the value assistive technology reads (§10.1)
    if (published->node.role() == albor::SemanticRole::TextField || published->node.role() == albor::SemanticRole::ComboBox)
        return [NSString stringWithUTF8String:published->node.value().c_str()];
    // a tab item's value is its selected state, because the radio button role reads a value (§10.1)
    if (published->node.role() == albor::SemanticRole::TabItem)
        return published->node.selected() ? @"1" : @"0";
    // a stepper announces the number it carries as a number, because an incrementor adjusts a numeric value (§10.1)
    if (published->node.role() == albor::SemanticRole::NumericStepper)
        return @(std::strtod(std::string(published->node.value()).c_str(), nullptr));
    // a slider announces the bounded number it carries, which is the value its range pattern exposes (§10.1, §10.2)
    if (published->node.role() == albor::SemanticRole::Slider) {
        // a slider without a published range falls back to its text, because a hand built node may carry only that (§10.1)
        if (!published->node.has_range())
            return @(std::strtod(std::string(published->node.value()).c_str(), nullptr));
        return @(published->node.range().value);
    }
    // only a checkable node otherwise carries a value, because nothing else has one to report (§10.1)
    if (published->node.check() == albor::CheckState::NotCheckable)
        return nil;
    // the mixed state has no single string, so it announces its own name (§10.1)
    if (published->node.check() == albor::CheckState::Indeterminate)
        return @"mixed";
    // the two definite states announce the word assistive technology expects (§10.1)
    return published->node.checked() ? @"1" : @"0";
}

// override: the expanded flag is the open popup state a combo box or a submenu row announces (§10.1)
- (NSNumber*)accessibilityExpanded {
    // the publication this element names is the one the bridge assigned (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // only a combo box or a submenu row carries an expanded state, because those are the nodes that open a popup (§10.1)
    if (published == nullptr || (published->node.role() != albor::SemanticRole::ComboBox && (published->node.role() != albor::SemanticRole::MenuItem || !published->node.has_action(albor::action_name(albor::SemanticActionKind::Expand)))))
        return nil;
    // the state is the same one the portable semantic node carries (§10.1)
    return @(published->node.expanded());
}

// override: the legacy attribute surface carries the menu mark, which AppKit still asks for (§10.2)
- (NSArray<NSAccessibilityAttributeName>*)accessibilityAttributeNames {
    // the base names are the ones the element already answers, which the added mark must not replace (§10.2)
    NSArray<NSAccessibilityAttributeName>* base = [super accessibilityAttributeNames];
    NSMutableArray<NSAccessibilityAttributeName>* names = base != nil ? [NSMutableArray arrayWithArray:base] : [NSMutableArray array];
    // a menu row adds the mark character, which is where AppKit reads a checked item (§10.2, §8.4)
    const Published* published = static_cast<const Published*>(self.publication);
    if (published != nullptr && published->node.role() == albor::SemanticRole::MenuItem)
        [names addObject:@"AXMenuItemMarkChar"];
    return names;
}

// override: report the mark the legacy menu item attribute names, while the value stays the accelerator (§10.2)
- (id)accessibilityAttributeValue:(NSAccessibilityAttributeName)attribute {
    // the menu mark is the one attribute this element adds to the base publication (§10.2)
    if ([attribute isEqualToString:@"AXMenuItemMarkChar"]) {
        const Published* published = static_cast<const Published*>(self.publication);
        // a non menu node has no mark to report (§10.2)
        if (published == nullptr || published->node.role() != albor::SemanticRole::MenuItem)
            return nil;
        // a checked row carries the check mark, while an unchecked one carries the empty mark (§8.4)
        return published->node.checked() ? @"\u2713" : @"";
    }
    // every other attribute keeps the base answer, which is the modern protocol bridge (§10.2)
    return [super accessibilityAttributeValue:attribute];
}

// override: press is the action assistive technology sends to a push control (§10.1)
- (BOOL)accessibilityPerformPress {
    // the publication this element names is the one the bridge assigned (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // a node with no publication cannot be pressed, which the protocol reports as a refusal (§10.1)
    if (published == nullptr)
        return NO;
    // an open combo box or submenu closes on a second press, which is the toggle a trigger offers (§8.3, §10.2)
    if ((published->node.role() == albor::SemanticRole::ComboBox || published->node.role() == albor::SemanticRole::MenuItem) && published->node.expanded() && published->node.has_action(albor::action_name(albor::SemanticActionKind::Collapse)))
        return published->node.invoke(albor::action_name(albor::SemanticActionKind::Collapse));
    // the portable table names the press action for the role, which both platform bridges read (§10.2, AD-16)
    const std::optional<albor::SemanticActionKind> primary = albor::primary_action(published->node.role());
    // a role with no press action refuses the request, which the protocol reports (§10.2)
    if (!primary.has_value())
        return NO;
    return published->node.invoke(albor::action_name(*primary));
}

// override: increment is the action a slider or a stepper receives from assistive technology (§10.1)
- (BOOL)accessibilityPerformIncrement {
    // the publication this element names is the one the bridge assigned (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // only a role the portable table names as incrementable accepts the request (§10.2)
    if (published == nullptr || !albor::role_supports_action(published->node.role(), albor::SemanticActionKind::Increment))
        return NO;
    return published->node.invoke(albor::action_name(albor::SemanticActionKind::Increment));
}

// override: decrement is the action a slider or a stepper receives from assistive technology (§10.1)
- (BOOL)accessibilityPerformDecrement {
    // the publication this element names is the one the bridge assigned (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // only a role the portable table names as decrementable accepts the request (§10.2)
    if (published == nullptr || !albor::role_supports_action(published->node.role(), albor::SemanticActionKind::Decrement))
        return NO;
    return published->node.invoke(albor::action_name(albor::SemanticActionKind::Decrement));
}

// override: the children come from the published tree, which is where the hierarchy lives (§10.2)
- (NSArray*)accessibilityChildren {
    // the publication this element carries the index its children are found by (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // an element with no publication has no children, which is the quiet default (§10.2)
    if (published == nullptr || self.owner == nil)
        return nil;
    // the owner walks the tree, which is the only place the hierarchy is recorded (§10.2)
    return [self.owner child_elements_of_index:published->index];
}

// override: the chosen children come from the published tree, which is where the selection lives (§10.2)
- (NSArray*)accessibilitySelectedChildren {
    // the publication this element carries the index its chosen children are found by (§10.2)
    const Published* published = static_cast<const Published*>(self.publication);
    // only a radio group announces a selection of children, which the other roles leave to their own items (§10.1)
    if (published == nullptr || self.owner == nil || published->node.role() != albor::SemanticRole::RadioGroup)
        return nil;
    // the owner walks the tree, which is the only place the selection is recorded (§10.2)
    return [self.owner selected_child_elements_of_index:published->index];
}
@end

namespace albor::accessibility::platform
{
    namespace
    {
        // the macos bridge, which owns what it published and the window it publishes into (§10.2)
        class MacosAccessibilityAdapter final : public AccessibilityAdapter
        {
        public:
            // the conforming object the protocol is answered through, which objective c requires (§10.2)
            AlborAccessibilityBridge* m_owner = [[AlborAccessibilityBridge alloc] init];

            MacosAccessibilityAdapter() {
                // the bridge is told how to answer a child query, or every element reports no children (§10.2)
                m_owner.children_provider = ^NSArray*(std::size_t index) {
                  return child_elements_of(m_published, m_tree, index);
                };
                // the bridge is told how to answer a selection query, or every group reports no selection (§10.2)
                m_owner.selected_children_provider = ^NSArray*(std::size_t index) {
                  return selected_child_elements_of(m_published, m_tree, index);
                };
            }

            void attach_window(NativeWindowHandle window) override {
                // the old publication is dropped first, because the window still points at its elements (§10.2)
                clear();
                // the window this bridge publishes into, which the caller owns and the bridge does not (§5.2)
                m_window = (__bridge NSWindow*)window.object();
            }

            void publish(const SemanticTree& tree) override {
                // the publication being replaced decides whether the structure changed, which a client re-reads (§10.2)
                const std::size_t previous_count = m_tree.size();
                const std::vector<std::size_t> previous_roots = root_indices(m_tree);
                // the previous publication is dropped, because assistive technology reads one tree at a time (§10.2)
                clear();
                // the tree is kept whole, because the parent links are what build the hierarchy (§10.2)
                m_tree = tree;
                // the set is reserved up front, because a publication points into itself and must not move (§10.2)
                m_published.reserve(m_tree.size());
                // every node becomes an element, in the order the tree holds them (§10.2)
                for (std::size_t index = 0; index < m_tree.size(); index++) {
                    // the node is copied into the bridge, which is what keeps the element's pointer valid (§10.2)
                    m_published.push_back(Published{.node = *m_tree.at(index), .index = index});
                    // the element reads the stored copy, so nothing the caller does can dangle it (§10.2)
                    m_published.back().element = [[AlborAccessibilityElement alloc] init];
                    // the element reaches its node through the publication, which is the one pointer it needs (§10.2)
                    m_published.back().element.publication = &m_published.back();
                    // the element is told which bridge published it, which is where children come from (§10.2)
                    m_published.back().element.owner = m_owner;
                }
                // the count is what a coverage test asserts on (§10.2)
                m_count = m_published.size();
                // the tree is handed to the window, which is how assistive technology reaches it at all (§10.2)
                attach_to_window(m_tree.size() != previous_count || root_indices(m_tree) != previous_roots);
            }

            void detach_window() override {
                // the publication goes first, because the window must not keep elements that are going away (§10.2)
                clear();
                // the window reference is dropped last, because clearing empties the window it still points at (§5.2)
                m_window = nil;
            }

            [[nodiscard]] std::size_t published_node_count() const override { return m_count; }

        private:
            // drop every publication, which a rebuild and a detach both need (§10.2)
            void clear() {
                // the window is emptied before the elements go, because a reader must not see a released element (§10.2)
                detach_from_window();
                // the set is cleared, which releases each element and each node copy (§10.2)
                m_published.clear();
                // the tree goes with it, because a cleared bridge publishes nothing (§10.2)
                m_tree.clear();
                // the count follows the set, because a cleared bridge publishes nothing (§10.2)
                m_count = 0;
            }

            // the window the bridge publishes into, which the caller owns (§5.2, §10.2)
            NSWindow* m_window = nil;

            // the tree as published, which the parent links are read from (§10.2)
            SemanticTree m_tree;

            // what was published, which owns both the nodes and the elements (§10.2)
            std::vector<Published> m_published;

            // how many nodes the last publication held, which a coverage test reads (§10.2)
            std::size_t m_count = 0;

            // the root index of the published tree, which is the node assistive technology enters by (§10.1)
            [[nodiscard]] std::size_t root_index() const {
                // the root is the node with no parent, which is the only one a tree has (§10.1)
                for (std::size_t index = 0; index < m_tree.size(); index++)
                    if (m_tree.parent_of(index) == SemanticTree::NO_PARENT)
                        return index;
                // a tree with no root has nothing to announce, which is the quiet default (§10.2)
                return SemanticTree::NO_PARENT;
            }

            // hand the published root to the window, which is what makes the tree reachable (§10.2)
            void attach_to_window(bool announce) {
                // a bridge with no window publishes into nothing, which is the quiet default (§10.2)
                NSView* view = content_view();
                if (view == nil)
                    return;
                // an empty publication leaves the view empty, because a reader must not see a dead tree (§10.2)
                const std::size_t root = root_index();
                if (root == SemanticTree::NO_PARENT || root >= m_published.size()) {
                    view.accessibilityChildren = @[];
                    // a structure that changed tells the view, which a reader re-reads the children from (§10.2)
                    if (announce)
                        NSAccessibilityPostNotification(view, NSAccessibilityLayoutChangedNotification);
                    return;
                }
                // the content view announces the published root, so the reader walks the tree from there (§10.2)
                view.accessibilityChildren = @[ m_published[root].element ];
                // a structure that changed tells the view, which a reader re-reads the children from (§10.2)
                if (announce)
                    NSAccessibilityPostNotification(view, NSAccessibilityLayoutChangedNotification);
            }

            // take the tree back out of the window, which a rebuild and a detach both need (§10.2)
            void detach_from_window() {
                // a bridge with no window has nothing to empty, which is the quiet default (§10.2)
                NSView* view = content_view();
                if (view == nil)
                    return;
                // the view is emptied, because the elements it held are about to be released (§10.2)
                view.accessibilityChildren = @[];
            }

            // the view the window announces, which is where the published tree is handed to assistive technology (§10.2)
            [[nodiscard]] NSView* content_view() const {
                // a bridge with no object publishes into nothing, which is the quiet default (§10.2)
                if (m_window == nil)
                    return nil;
                // the window a handle named directly is the one appkit asks (§10.2)
                if ([m_window isKindOfClass:[NSWindow class]])
                    return ((NSWindow*)m_window).contentView;
                // a content view a handle named is announced through itself (§10.2)
                if ([m_window isKindOfClass:[NSView class]])
                    return (NSView*)m_window;
                // a layer the renderer attaches to reaches its window through the view AppKit made its delegate (§5.3)
                if ([m_window isKindOfClass:[CALayer class]]) {
                    // the delegate of a layer backed view is the view, which is what carries the window (§5.3)
                    id delegate = ((CALayer*)m_window).delegate;
                    // a delegate that is not a view cannot carry a window, which the quiet default states (§5.3)
                    if (![delegate isKindOfClass:[NSView class]])
                        return nil;
                    // the view's window is the one the tree publishes into (§10.2)
                    return ((NSView*)delegate).window.contentView;
                }
                // an object of no supported kind announces nothing, which is quieter than forwarding into it (§10.2)
                return nil;
            }
        };
    } // namespace

    bool available() {
        // the application kit accessibility protocol is present on every macos build this project supports (§10.2)
        return true;
    }

    std::unique_ptr<AccessibilityAdapter> build() {
        // the bridge is handed back by value, which the caller owns for the life of the application (§10.2)
        return std::make_unique<MacosAccessibilityAdapter>();
    }
} // namespace albor::accessibility::platform
