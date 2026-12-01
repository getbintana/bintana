function Main() {
    Console.WriteLine(`Provider=${Keyring.Provider}`);

    if (Keyring.Provider !== "File") {
        Console.WriteLine("NOT_FILE");
        Application.Quit(2);
        return;
    }

    Keyring.Store("service", "key", "value-✓", (ok) => {
        Console.WriteLine(`STORE=${ok}`);
        Application.Quit(ok ? 0 : 3);
    });
}
