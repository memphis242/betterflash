.pragma library

function value(tags) {
    const match = String(tags || "").match(/(?:^|,)\s*betterflash:difficulty:([1-5])\s*(?=,|$)/i)
    return match ? Number(match[1]) : 0
}
function ordinaryTags(tags) {
    return String(tags || "").split(",").map(tag => tag.trim()).filter(tag => tag && !/^betterflash:difficulty:[1-5]$/i.test(tag))
}
function matches(left, right) {
    return ordinaryTags(left).join(", ") === ordinaryTags(right).join(", ") && value(left) === value(right)
}
function withValue(tags, rating) {
    return [tags.trim(), rating ? "betterflash:difficulty:" + rating : ""].filter(item => item.length > 0).join(", ")
}
