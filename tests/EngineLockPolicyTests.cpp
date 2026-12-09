// D-489: la regla pura del desbloqueo del motor. El host manda: con la UI o el
// host sonando no se desbloquea; parados los dos, hace falta la ventana de
// confirmacion (500 ms) para que una notificacion perdida no deje el selector
// bloqueado para siempre ni un Play optimista lo desbloquee.
#include "../Source/UI/EngineLockPolicy.h"
#include "TestAssert.h"
#include <iostream>

int main()
{
    using pitchnet::shouldReleaseEngineLock;

    CHECK(!shouldReleaseEngineLock(true, false, 5000.0));
    CHECK(!shouldReleaseEngineLock(false, true, 5000.0));
    CHECK(!shouldReleaseEngineLock(true, true, 5000.0));

    CHECK(!shouldReleaseEngineLock(false, false, 0.0));
    CHECK(!shouldReleaseEngineLock(false, false, 499.9));
    CHECK(shouldReleaseEngineLock(false, false, 500.0));
    CHECK(shouldReleaseEngineLock(false, false, 1000.0));

    CHECK(!shouldReleaseEngineLock(false, false, -1.0));
    CHECK(!shouldReleaseEngineLock(false, false, 500.0, -1.0));
    CHECK(shouldReleaseEngineLock(false, false, 0.0, 0.0));

    std::cout << "D-489: UI/host mandan, ventana de "
              << pitchnet::kEngineUnlockConfirmMs << " ms\n";
    std::cout << "EngineLockPolicyTests: en verde\n";
    return 0;
}
