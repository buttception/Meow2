/// @file
/// @brief Registering the game UI components (UiComponents.h).

#include <Meow2/GameUi/UiComponents.h>

#include <utility>

namespace Meow2::GameUi
{
void registerUiComponents(Scene::ComponentRegistry& registry)
{
    using Scene::component;
    using Scene::field;
    using Scene::withAssetKind;

    using C = UiCanvas;
    registry.add(component<C>("UiCanvas", 1,
                              {field<C>("scaleMode", [](C& c) -> auto& { return c.scaleMode; }),
                               field<C>("referenceWidth", [](C& c) -> auto& { return c.referenceWidth; }),
                               field<C>("referenceHeight", [](C& c) -> auto& { return c.referenceHeight; }),
                               field<C>("match", [](C& c) -> auto& { return c.match; }),
                               field<C>("scale", [](C& c) -> auto& { return c.scale; }),
                               field<C>("sortOrder", [](C& c) -> auto& { return c.sortOrder; })}));

    using R = UiRect;
    registry.add(component<R>(
        "UiRect", 1,
        {field<R>("anchorMinX", [](R& c) -> auto& { return c.anchorMinX; }),
         field<R>("anchorMinY", [](R& c) -> auto& { return c.anchorMinY; }),
         field<R>("anchorMaxX", [](R& c) -> auto& { return c.anchorMaxX; }),
         field<R>("anchorMaxY", [](R& c) -> auto& { return c.anchorMaxY; }),
         field<R>("pivotX", [](R& c) -> auto& { return c.pivotX; }),
         field<R>("pivotY", [](R& c) -> auto& { return c.pivotY; }), field<R>("x", [](R& c) -> auto& { return c.x; }),
         field<R>("y", [](R& c) -> auto& { return c.y; }), field<R>("width", [](R& c) -> auto& { return c.width; }),
         field<R>("height", [](R& c) -> auto& { return c.height; }),
         field<R>("order", [](R& c) -> auto& { return c.order; }),
         field<R>("visible", [](R& c) -> auto& { return c.visible; })}));

    using I = UiImage;
    registry.add(component<I>("UiImage", 1,
                              {withAssetKind(field<I>("texture", [](I& c) -> auto& { return c.texture; }), "texture"),
                               field<I>("color", [](I& c) -> auto& { return c.color; }),
                               field<I>("mode", [](I& c) -> auto& { return c.mode; }),
                               field<I>("borderLeft", [](I& c) -> auto& { return c.borderLeft; }),
                               field<I>("borderRight", [](I& c) -> auto& { return c.borderRight; }),
                               field<I>("borderTop", [](I& c) -> auto& { return c.borderTop; }),
                               field<I>("borderBottom", [](I& c) -> auto& { return c.borderBottom; }),
                               field<I>("borderScale", [](I& c) -> auto& { return c.borderScale; }),
                               field<I>("preserveAspect", [](I& c) -> auto& { return c.preserveAspect; }),
                               field<I>("regionX", [](I& c) -> auto& { return c.regionX; }),
                               field<I>("regionY", [](I& c) -> auto& { return c.regionY; }),
                               field<I>("regionWidth", [](I& c) -> auto& { return c.regionWidth; }),
                               field<I>("regionHeight", [](I& c) -> auto& { return c.regionHeight; })}));

    using T = UiText;
    registry.add(component<T>("UiText", 1,
                              {withAssetKind(field<T>("font", [](T& c) -> auto& { return c.font; }), "font"),
                               field<T>("text", [](T& c) -> auto& { return c.text; }),
                               field<T>("size", [](T& c) -> auto& { return c.size; }),
                               field<T>("color", [](T& c) -> auto& { return c.color; }),
                               field<T>("alignX", [](T& c) -> auto& { return c.alignX; }),
                               field<T>("alignY", [](T& c) -> auto& { return c.alignY; }),
                               field<T>("wrap", [](T& c) -> auto& { return c.wrap; }),
                               field<T>("overflow", [](T& c) -> auto& { return c.overflow; }),
                               field<T>("lineSpacing", [](T& c) -> auto& { return c.lineSpacing; }),
                               field<T>("outlineWidth", [](T& c) -> auto& { return c.outlineWidth; }),
                               field<T>("outlineColor", [](T& c) -> auto& { return c.outlineColor; }),
                               field<T>("shadowX", [](T& c) -> auto& { return c.shadowX; }),
                               field<T>("shadowY", [](T& c) -> auto& { return c.shadowY; }),
                               field<T>("shadowColor", [](T& c) -> auto& { return c.shadowColor; }),
                               field<T>("richText", [](T& c) -> auto& { return c.richText; })}));

    using G = UiLayoutGroup;
    registry.add(component<G>("UiLayoutGroup", 1,
                              {field<G>("kind", [](G& c) -> auto& { return c.kind; }),
                               field<G>("paddingLeft", [](G& c) -> auto& { return c.paddingLeft; }),
                               field<G>("paddingRight", [](G& c) -> auto& { return c.paddingRight; }),
                               field<G>("paddingTop", [](G& c) -> auto& { return c.paddingTop; }),
                               field<G>("paddingBottom", [](G& c) -> auto& { return c.paddingBottom; }),
                               field<G>("spacing", [](G& c) -> auto& { return c.spacing; }),
                               field<G>("cellWidth", [](G& c) -> auto& { return c.cellWidth; }),
                               field<G>("cellHeight", [](G& c) -> auto& { return c.cellHeight; }),
                               field<G>("columns", [](G& c) -> auto& { return c.columns; }),
                               field<G>("childAlignment", [](G& c) -> auto& { return c.childAlignment; }),
                               field<G>("expandWidth", [](G& c) -> auto& { return c.expandWidth; }),
                               field<G>("expandHeight", [](G& c) -> auto& { return c.expandHeight; })}));

    using E = UiLayoutElement;
    registry.add(component<E>("UiLayoutElement", 1,
                              {field<E>("preferredWidth", [](E& c) -> auto& { return c.preferredWidth; }),
                               field<E>("preferredHeight", [](E& c) -> auto& { return c.preferredHeight; }),
                               field<E>("flexibleWidth", [](E& c) -> auto& { return c.flexibleWidth; }),
                               field<E>("flexibleHeight", [](E& c) -> auto& { return c.flexibleHeight; }),
                               field<E>("ignoreLayout", [](E& c) -> auto& { return c.ignoreLayout; })}));

    using B = UiButton;
    registry.add(component<B>("UiButton", 1, {field<B>("interactable", [](B& c) -> auto& { return c.interactable; })}));

    using O = UiToggle;
    registry.add(component<O>("UiToggle", 1,
                              {field<O>("isOn", [](O& c) -> auto& { return c.isOn; }),
                               field<O>("interactable", [](O& c) -> auto& { return c.interactable; }),
                               field<O>("checkmark", [](O& c) -> auto& { return c.checkmark; })}));

    using S = UiSlider;
    registry.add(component<S>("UiSlider", 1,
                              {field<S>("value", [](S& c) -> auto& { return c.value; }),
                               field<S>("minValue", [](S& c) -> auto& { return c.minValue; }),
                               field<S>("maxValue", [](S& c) -> auto& { return c.maxValue; }),
                               field<S>("wholeNumbers", [](S& c) -> auto& { return c.wholeNumbers; }),
                               field<S>("direction", [](S& c) -> auto& { return c.direction; }),
                               field<S>("fill", [](S& c) -> auto& { return c.fill; }),
                               field<S>("handle", [](S& c) -> auto& { return c.handle; }),
                               field<S>("interactable", [](S& c) -> auto& { return c.interactable; })}));

    using P = UiProgressBar;
    registry.add(component<P>("UiProgressBar", 1,
                              {field<P>("value", [](P& c) -> auto& { return c.value; }),
                               field<P>("direction", [](P& c) -> auto& { return c.direction; }),
                               field<P>("fill", [](P& c) -> auto& { return c.fill; })}));

    using N = UiColorTint;
    registry.add(component<N>("UiColorTint", 1,
                              {field<N>("target", [](N& c) -> auto& { return c.target; }),
                               field<N>("normal", [](N& c) -> auto& { return c.normal; }),
                               field<N>("highlighted", [](N& c) -> auto& { return c.highlighted; }),
                               field<N>("pressed", [](N& c) -> auto& { return c.pressed; }),
                               field<N>("selected", [](N& c) -> auto& { return c.selected; }),
                               field<N>("disabled", [](N& c) -> auto& { return c.disabled; }),
                               field<N>("fadeDuration", [](N& c) -> auto& { return c.fadeDuration; })}));

    using M = UiMask;
    registry.add(component<M>("UiMask", 1, {field<M>("enabled", [](M& c) -> auto& { return c.enabled; })}));

    using V = UiNavigation;
    registry.add(component<V>("UiNavigation", 1,
                              {field<V>("up", [](V& c) -> auto& { return c.up; }),
                               field<V>("down", [](V& c) -> auto& { return c.down; }),
                               field<V>("left", [](V& c) -> auto& { return c.left; }),
                               field<V>("right", [](V& c) -> auto& { return c.right; })}));

    using F = UiInputField;
    registry.add(component<F>("UiInputField", 1,
                              {field<F>("text", [](F& c) -> auto& { return c.text; }),
                               field<F>("textElement", [](F& c) -> auto& { return c.textElement; }),
                               field<F>("placeholder", [](F& c) -> auto& { return c.placeholder; }),
                               field<F>("contentType", [](F& c) -> auto& { return c.contentType; }),
                               field<F>("lineType", [](F& c) -> auto& { return c.lineType; }),
                               field<F>("characterLimit", [](F& c) -> auto& { return c.characterLimit; }),
                               field<F>("characterPattern", [](F& c) -> auto& { return c.characterPattern; }),
                               field<F>("validPattern", [](F& c) -> auto& { return c.validPattern; }),
                               field<F>("valid", [](F& c) -> auto& { return c.valid; }),
                               field<F>("readOnly", [](F& c) -> auto& { return c.readOnly; }),
                               field<F>("interactable", [](F& c) -> auto& { return c.interactable; }),
                               field<F>("caretColor", [](F& c) -> auto& { return c.caretColor; }),
                               field<F>("selectionColor", [](F& c) -> auto& { return c.selectionColor; })}));

    using L = UiScrollRect;
    registry.add(component<L>("UiScrollRect", 1,
                              {field<L>("content", [](L& c) -> auto& { return c.content; }),
                               field<L>("viewport", [](L& c) -> auto& { return c.viewport; }),
                               field<L>("horizontal", [](L& c) -> auto& { return c.horizontal; }),
                               field<L>("vertical", [](L& c) -> auto& { return c.vertical; }),
                               field<L>("scrollX", [](L& c) -> auto& { return c.scrollX; }),
                               field<L>("scrollY", [](L& c) -> auto& { return c.scrollY; }),
                               field<L>("wheelSpeed", [](L& c) -> auto& { return c.wheelSpeed; }),
                               field<L>("horizontalBar", [](L& c) -> auto& { return c.horizontalBar; }),
                               field<L>("verticalBar", [](L& c) -> auto& { return c.verticalBar; })}));

    using D = UiDropdown;
    registry.add(component<D>("UiDropdown", 1,
                              {field<D>("options", [](D& c) -> auto& { return c.options; }),
                               field<D>("value", [](D& c) -> auto& { return c.value; }),
                               field<D>("caption", [](D& c) -> auto& { return c.caption; }),
                               field<D>("list", [](D& c) -> auto& { return c.list; }),
                               field<D>("itemTemplate", [](D& c) -> auto& { return c.itemTemplate; }),
                               field<D>("interactable", [](D& c) -> auto& { return c.interactable; })}));

    using W = UiWorldCanvas;
    registry.add(component<W>("UiWorldCanvas", 1,
                              {field<W>("width", [](W& c) -> auto& { return c.width; }),
                               field<W>("height", [](W& c) -> auto& { return c.height; }),
                               field<W>("unitsPerMeter", [](W& c) -> auto& { return c.unitsPerMeter; }),
                               field<W>("curve", [](W& c) -> auto& { return c.curve; }),
                               field<W>("facing", [](W& c) -> auto& { return c.facing; }),
                               field<W>("onTop", [](W& c) -> auto& { return c.onTop; }),
                               field<W>("brightness", [](W& c) -> auto& { return c.brightness; })}));

    using X = UiEffects;
    registry.add(component<X>("UiEffects", 1,
                              {field<X>("colorFringe", [](X& c) -> auto& { return c.colorFringe; }),
                               field<X>("colorSplit", [](X& c) -> auto& { return c.colorSplit; }),
                               field<X>("lens", [](X& c) -> auto& { return c.lens; }),
                               field<X>("waveSize", [](X& c) -> auto& { return c.waveSize; }),
                               field<X>("waveLength", [](X& c) -> auto& { return c.waveLength; }),
                               field<X>("waveSpeed", [](X& c) -> auto& { return c.waveSpeed; }),
                               field<X>("glitch", [](X& c) -> auto& { return c.glitch; })}));

    using A = UiArc;
    registry.add(component<A>("UiArc", 1,
                              {field<A>("color", [](A& c) -> auto& { return c.color; }),
                               field<A>("startAngle", [](A& c) -> auto& { return c.startAngle; }),
                               field<A>("sweep", [](A& c) -> auto& { return c.sweep; }),
                               field<A>("thickness", [](A& c) -> auto& { return c.thickness; }),
                               field<A>("fill", [](A& c) -> auto& { return c.fill; })}));

    using K = UiBrackets;
    registry.add(component<K>("UiBrackets", 1,
                              {field<K>("color", [](K& c) -> auto& { return c.color; }),
                               field<K>("length", [](K& c) -> auto& { return c.length; }),
                               field<K>("thickness", [](K& c) -> auto& { return c.thickness; })}));

    using Q = UiFollow;
    registry.add(component<Q>("UiFollow", 1,
                              {field<Q>("target", [](Q& c) -> auto& { return c.target; }),
                               field<Q>("offset", [](Q& c) -> auto& { return c.offset; }),
                               field<Q>("fit", [](Q& c) -> auto& { return c.fit; }),
                               field<Q>("padding", [](Q& c) -> auto& { return c.padding; }),
                               field<Q>("minSize", [](Q& c) -> auto& { return c.minSize; }),
                               field<Q>("maxDistance", [](Q& c) -> auto& { return c.maxDistance; }),
                               field<Q>("stayOnScreen", [](Q& c) -> auto& { return c.stayOnScreen; }),
                               field<Q>("edgeMargin", [](Q& c) -> auto& { return c.edgeMargin; }),
                               field<Q>("frame", [](Q& c) -> auto& { return c.frame; }),
                               field<Q>("pointer", [](Q& c) -> auto& { return c.pointer; })}));
}
} // namespace Meow2::GameUi
