import QtQml

QtObject {
    property int seed: 17
    property int doubled: seed * 2
    function value(): int { return doubled + 1 }
}
