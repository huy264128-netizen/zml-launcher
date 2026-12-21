#include "GameRunner/AbstractGameRunner.hpp"

AbstractGameRunner::AbstractGameRunner(AppContext &context, DotMinecraft &directory,
                                     Instance &gameInstance, QObject *parent)
    : QObject(parent), appContext(context), dotMinecraft(directory),
      instance(gameInstance) {}
