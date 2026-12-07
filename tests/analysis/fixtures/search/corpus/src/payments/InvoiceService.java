package payments;

public class InvoiceService {
    public Invoice createInvoice(String customer) {
        return new Invoice();
    }

    public void sendInvoiceEmail(Invoice invoice) {}
}

class Invoice {}
