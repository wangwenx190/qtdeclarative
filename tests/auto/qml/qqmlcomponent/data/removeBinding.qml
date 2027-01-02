import QtQml 2.15

QtObject {
    id: root
    objectName: "400"

    property Component c: Component {
        id: customItem
        QtObject {
            objectName: root.objectName
        }
    }

    property string result: {
        const properties = {
            "objectName": "42",
        }
        const item = customItem.createObject(root, properties)
        return item.objectName;
    }

    property string result2: {
        const properties = {
            "objectName": "43",
        }

        // Extra arguments to the typed overload must not disturb the initial properties.
        const item = customItem.createObject(root, properties, 13)

        return item.objectName;
    }
}
