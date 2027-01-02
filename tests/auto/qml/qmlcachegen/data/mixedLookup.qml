import QtQml

QtObject {
    property int seed: 17
    property int doubled: seed * 2
    function buildMap() {
        const map = {}
        for (const key of ["0", "01", "4294967294", "4294967295", "汉字", "@tag", "Aa", "BB"])
            map[key] = key
        return map
    }
}
