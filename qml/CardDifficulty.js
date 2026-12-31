.pragma library

function labels() {
    return ["Not set", "Very easy", "Easy", "Medium", "Hard", "Very hard", "Serious challenge", "Elite"]
}
function label(tags) {
    return labels()[value(tags)]
}
function filterOptions() {
    return [{value: "", label: "Any difficulty"}].concat(
        labels().map((name, index) => ({value: index ? String(index) : "unset", label: name})))
}
function value(tags) {
    const match = String(tags || "").match(/(?:^|,)\s*betterflash:difficulty:([1-7])\s*(?=,|$)/i)
    return match ? Number(match[1]) : 0
}
function ordinaryTags(tags) {
    const entries = Array.isArray(tags) ? tags : String(tags || "").split(",")
    return entries.map(tag => String(tag).trim()).filter(tag => tag && !/^betterflash:difficulty:[1-7]$/i.test(tag))
}
function matches(left, right) {
    return ordinaryTags(left).join(", ") === ordinaryTags(right).join(", ") && value(left) === value(right)
}
function withValue(tags, rating) {
    return [tags.trim(), rating ? "betterflash:difficulty:" + rating : ""].filter(item => item.length > 0).join(", ")
}
