#pragma once

#include "../models.h"
#include <QUndoCommand>
#include <functional>

class TextureChannelAssignCommand : public QUndoCommand {
public:
    TextureChannelAssignCommand(TextureProjectPtr project,
                                TextureChannel channel,
                                const ChannelRef& oldRef,
                                const ChannelRef& newRef,
                                std::function<void()> syncViewer);

    void redo() override;
    void undo() override;

private:
    void apply(const ChannelRef& ref);

    TextureProjectPtr _project;
    TextureChannel _channel;
    ChannelRef _oldRef, _newRef;
    std::function<void()> _syncViewer;
    bool _firstRedo = true;
};
