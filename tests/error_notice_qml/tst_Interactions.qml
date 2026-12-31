import QtQuick
import QtQuick.Controls
import QtTest
import "."

Item {
    width: 500
    height: 700

    Component {
        id: errorComponent
        ErrorBlock {
            width: 440
            property bool allowed: true
            visible: allowed && message.length > 0
        }
    }
    Component {
        id: generationComponent
        GenerationErrorNotice { width: 440 }
    }

    TestCase {
        name: "ErrorNoticeInteractions"
        when: windowShown

        function test_dismissPreservesSourceAndRestoresVisibilityBinding() {
            const error = createTemporaryObject(errorComponent, parent, {message: "Failure one"})
            verify(error !== null)
            const dismiss = findChild(error, "dismissError")
            verify(dismiss !== null, "An inline error needs a dismissal action")
            mouseClick(dismiss)
            compare(error.visible, false)
            compare(error.message, "Failure one")

            error.allowed = false
            error.message = "Failure two"
            compare(error.visible, false)
            error.allowed = true
            compare(error.visible, true)
            mouseClick(dismiss)
            error.details = "Additional cause"
            compare(error.visible, true)
            mouseClick(dismiss)
            error.message = ""
            error.message = "Failure two"
            compare(error.visible, true)
        }

        function test_generationDismissalResetsForNewFailure() {
            const notice = createTemporaryObject(generationComponent, parent, {message: "Generation failed"})
            verify(notice !== null)
            const dismiss = findChild(notice, "dismissGenerationError")
            verify(dismiss !== null, "A generation error needs a dismissal action")
            mouseClick(dismiss)
            compare(notice.visible, false)
            compare(notice.message, "Generation failed")
            notice.details = "Changed upstream cause"
            compare(notice.visible, true)
        }

        function test_errorCanUseItsContainingDialogsCloseAction() {
            const error = createTemporaryObject(errorComponent, parent, {
                message: "Failure in a dedicated error dialog", dismissible: false
            })
            verify(error !== null)
            const dismiss = findChild(error, "dismissError")
            verify(dismiss !== null)
            compare(dismiss.visible, false)
            compare(error.visible, true)
        }
    }
}
