// Real payments: connects the transaction to the payment server (Midtrans QRIS behind the
// Go backend of this repository) when BACKEND_URL and DEVICE_KEY are set in secrets.h.
#pragma once
#include "txsim.h"

// Starts the network task and attaches it to the transaction. False when no server is
// configured (or on a build without a network): the transaction then stays a simulation.
bool startPayment(txsim::Machine &machine);
